#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Audit declared XOS build ceilings and profile bindings without booting a guest."""

import argparse
from dataclasses import dataclass
import gzip
import hashlib
import json
from pathlib import Path
import re
import zlib


CAPACITY_FIELDS = (
    "processes",
    "system_threads",
    "thread_profile.legacy_limit",
    "thread_profile.maximum",
    "extended_thread_profile.maximum",
    "descriptors",
    "open_descriptions_per_process",
    "file_handles_per_session",
    "file_sessions",
    "file_descriptions_system",
    "file_objects_system",
    "virtual_memory.anonymous_fragments",
    "virtual_memory.other_fragments",
    "virtual_memory.anonymous_reserved_bytes",
    "virtual_memory.reservation_bytes",
    "virtual_memory.page_batch",
)
MANIFEST_BYTES_LIMIT = 16 << 20
MISSING = object()


@dataclass(frozen=True)
class manifest:
    data: dict
    size: int
    sha256: str


def read_manifest(path):
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rb") as stream:
        payload = stream.read(MANIFEST_BYTES_LIMIT + 1)
    if len(payload) > MANIFEST_BYTES_LIMIT:
        raise ValueError("decoded manifest exceeds 16 MiB")
    data = json.loads(payload, object_pairs_hook=unique_keys)
    if not isinstance(data, dict):
        raise ValueError("manifest must be a JSON object")
    return manifest(data, len(payload), hashlib.sha256(payload).hexdigest())


def unique_keys(pairs):
    values = {}
    for key, value in pairs:
        if key in values:
            raise ValueError("manifest contains a duplicate JSON member")
        values[key] = value
    return values


def lookup(data, *keys):
    for key in keys:
        if not isinstance(data, dict) or key not in data:
            return MISSING
        data = data[key]
    return data


def declared(value, valid):
    if value is MISSING:
        return {"status": "not_declared"}
    if not valid(value):
        return {"status": "invalid"}
    return {"status": "declared", "value": value}


def positive_integer(value):
    return type(value) is int and value > 0


def sha256_string(value):
    return isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value) is not None


def string(value):
    return isinstance(value, str)


def build_id_string(value):
    return isinstance(value, str) and re.fullmatch("[0-9a-f]{16}", value) is not None


def comparison(values):
    present = {value["value"] for value in values.values() if value["status"] == "declared"}
    if len(present) > 1:
        status = "mismatch"
    elif any(value["status"] != "declared" for value in values.values()):
        status = "incomplete"
    else:
        status = "consistent"
    return {"status": status, "sources": values}


def binding(left, right, valid, left_name, right_name):
    return comparison({left_name: declared(left, valid), right_name: declared(right, valid)})


def policy_count(policy, name):
    version = lookup(policy, "version")
    if version is MISSING:
        return {"status": "not_declared"}
    if type(version) is not int or version != 1:
        return {"status": "unsupported_policy_version"}
    return declared(lookup(policy, *name.split(".")), positive_integer)


def audit(inputs):
    system = inputs["system"].data
    native = inputs["native_sdk"]
    policies = {name: lookup(item.data, "resource_capacity") for name, item in inputs.items()}
    limits = {
        field: comparison({name: policy_count(policy, field) for name, policy in policies.items()})
        for field in CAPACITY_FIELDS
    }
    system_artifacts = lookup(system, "artifacts")
    system_header = lookup(system_artifacts, "resource_include/xos/resource_profile.h", "sha256")
    native_artifact = lookup(system_artifacts, "sdk/manifest.json")
    checks = {
        "native_build_id": binding(lookup(system, "build_id"), lookup(native.data, "build_id"),
                                   build_id_string, "system", "native_sdk"),
        "native_manifest_sha256": binding(lookup(native_artifact, "sha256"), native.sha256,
                                           sha256_string, "system", "native_sdk"),
        "native_manifest_bytes": binding(lookup(native_artifact, "bytes"), native.size,
                                         positive_integer, "system", "native_sdk"),
        "native_profile_sha256": binding(
            system_header, lookup(system_artifacts, "sdk/include/xos/resource_profile.h", "sha256"),
            sha256_string, "system_kernel", "system_native_header",
        ),
        "native_fd_declaration": binding(
            lookup(policies["native_sdk"], "descriptors"),
            lookup(native.data, "process_extensions", "fd_count"),
            positive_integer, "native_sdk_policy", "native_sdk_runtime",
        ),
    }

    pipe_policies = {"native_sdk": lookup(native.data, "process_extensions", "independent_pipe_transfer")}
    sdk_roles = {
        "threading_sdk": ("xos-threading-v1-experimental", "include/xos/resource_profile.h"),
        "glibc_sdk": ("xos_glibc_static_research_v1", "usr/include/xos/resource_profile.h"),
    }
    for name, (profile, header_path) in sdk_roles.items():
        if name not in inputs:
            continue
        sdk = inputs[name].data
        checks[f"{name}_role"] = binding(profile, lookup(sdk, "profile"), string,
                                        "expected", name)
        checks[f"{name}_profile_sha256"] = binding(system_header, lookup(sdk, "artifacts", header_path),
                                                   sha256_string, "system_kernel", name)
        if name == "threading_sdk":
            checks[f"{name}_fd_declaration"] = binding(
                lookup(policies[name], "descriptors"), lookup(sdk, "process_extensions", "fd_count"),
                positive_integer, "threading_sdk_policy", "threading_sdk_runtime",
            )
        else:
            checks["glibc_sdk_build_status"] = binding("static_sdk_built", lookup(sdk, "status"),
                                                       string, "expected", name)
        pipe_root = lookup(sdk, "process_extensions") if name == "threading_sdk" else sdk
        pipe_policies[name] = lookup(pipe_root, "independent_pipe_transfer")

    pipe_limits = {
        field: comparison({name: declared(lookup(policy, field), positive_integer)
                           for name, policy in pipe_policies.items()})
        for field in ("native_references_max", "global_pipe_objects_max")
    }
    system_pipe_capacity = {}
    for field, row in pipe_limits.items():
        policy_field = f"pipes.{field}"
        sources = {"system": policy_count(policies["system"], policy_field), **row["sources"]}
        for name in pipe_policies:
            if lookup(policies[name], "pipes") is not MISSING:
                sources[f"{name}_policy"] = policy_count(policies[name], policy_field)
        system_pipe_capacity[field] = comparison(sources)
    statuses = {row["status"] for row in (*limits.values(), *checks.values(), *pipe_limits.values())}
    # Historical system manifests have no pipe declaration. Keep auditing
    # their SDKs, and report the missing system values without guessing them.
    if lookup(policies["system"], "pipes") is not MISSING:
        statuses.update(row["status"] for row in system_pipe_capacity.values())
    if "mismatch" in statuses:
        status = "mismatch"
    elif "incomplete" in statuses:
        status = "incomplete"
    else:
        status = "consistent"
    return {
        "version": 1,
        "status": status,
        "scope": "declared_build_capacity",
        "runtime_usage": "not_observed",
        "inputs": {
            name: {"manifest_sha256": item.sha256, "decoded_bytes": item.size}
            for name, item in inputs.items()
        },
        "omitted_optional_inputs": [name for name in sdk_roles if name not in inputs],
        "capacity": limits,
        "sdk_pipe_declarations": pipe_limits,
        "system_pipe_capacity": system_pipe_capacity,
        "bindings": checks,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True, help="system manifest (.json or .json.gz)")
    parser.add_argument("--native-sdk", type=Path, required=True, help="system's exported native SDK manifest")
    parser.add_argument("--threading-sdk", type=Path, help="optional independent threading SDK manifest")
    parser.add_argument("--glibc-sdk", type=Path, help="optional independently built static glibc SDK manifest")
    inputs = {}
    for name, path in vars(parser.parse_args()).items():
        if path is None:
            continue
        try:
            inputs[name] = read_manifest(path)
        except (OSError, EOFError, ValueError, zlib.error) as error:
            parser.exit(2, f"{name}: {error}\n")
    report = audit(inputs)
    print(json.dumps(report, indent=2))
    return {"consistent": 0, "mismatch": 1, "incomplete": 2}[report["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
