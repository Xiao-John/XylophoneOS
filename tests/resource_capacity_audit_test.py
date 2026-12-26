#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the F20 host audit with policies and profile bytes from the real builders."""

from copy import deepcopy
import gzip
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from resource_capacity_manifest import resource_capacity_manifest_entry, write_resource_profile


def write_json(path, value):
    payload = (json.dumps(value) + "\n").encode()
    if path.suffix == ".gz":
        path.write_bytes(gzip.compress(payload))
    else:
        path.write_bytes(payload)
    return {"bytes": len(payload), "sha256": hashlib.sha256(payload).hexdigest()}


class resource_capacity_audit_test(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory(prefix="xos_resource_capacity_audit_")
        self.addCleanup(self.scratch.cleanup)
        self.directory = Path(self.scratch.name)
        self.system_path = self.directory / "system.json"
        self.native_path = self.directory / "native.json.gz"
        self.threading_path = self.directory / "threading.json"
        self.glibc_path = self.directory / "glibc.json"

    def fixtures(self, system_fd=512, sdk_fd=None, legacy=False, *, system_descriptions=None, sdk_descriptions=None):
        if sdk_fd is None:
            sdk_fd = system_fd
        if sdk_descriptions is None:
            sdk_descriptions = system_descriptions
        build_id = "8619656f7f2d1091"
        options = {"vma_anonymous_capacity": 512, "vma_other_capacity": 1024}
        system_policy = resource_capacity_manifest_entry(system_fd, files_description_capacity=system_descriptions, **options)
        sdk_policy = resource_capacity_manifest_entry(sdk_fd, files_description_capacity=sdk_descriptions, **options)
        pipe = dict(system_policy["pipes"])
        if legacy:
            system_policy.pop("pipes", None)
            sdk_policy.pop("pipes", None)
            pipe["global_pipe_objects_max"] = 8
        paths = (write_resource_profile(self.directory / name, fd, files_description_capacity=descriptions, **options)
                 for name, fd, descriptions in (("system", system_fd, system_descriptions),
                                                ("sdk", sdk_fd, sdk_descriptions)))
        system_digest, sdk_digest = (hashlib.sha256(path.read_bytes()).hexdigest() for path in paths)
        self.system = {
            "build_id": build_id,
            "resource_capacity": system_policy,
            "artifacts": {
                "resource_include/xos/resource_profile.h": {"sha256": system_digest},
                "sdk/include/xos/resource_profile.h": {"sha256": system_digest},
            },
        }
        self.native = {
            "build_id": build_id,
            "resource_capacity": deepcopy(system_policy),
            "process_extensions": {"fd_count": system_fd, "independent_pipe_transfer": dict(pipe)},
        }
        self.threading = {
            "profile": "xos-threading-v1-experimental",
            "resource_capacity": sdk_policy,
            "artifacts": {"include/xos/resource_profile.h": sdk_digest},
            "process_extensions": {"fd_count": sdk_fd, "independent_pipe_transfer": dict(pipe)},
        }
        self.glibc = {
            "profile": "xos_glibc_static_research_v1",
            "status": "static_sdk_built",
            "resource_capacity": sdk_policy,
            "artifacts": {"usr/include/xos/resource_profile.h": sdk_digest},
            "independent_pipe_transfer": dict(pipe),
        }

    def save(self):
        self.system["artifacts"]["sdk/manifest.json"] = write_json(self.native_path, self.native)
        write_json(self.system_path, self.system)
        write_json(self.threading_path, self.threading)
        write_json(self.glibc_path, self.glibc)

    def run_audit(self, *extra, expected=0):
        result = subprocess.run(
            [sys.executable, str(ROOT / "scripts/resource_capacity_audit.py"),
             "--system", self.system_path, "--native-sdk", self.native_path, *extra],
            capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, expected, result.stderr or result.stdout)
        return json.loads(result.stdout)

    def test_matching_profiles_and_declared_only_scope(self):
        self.fixtures()
        self.save()
        report = self.run_audit("--threading-sdk", self.threading_path, "--glibc-sdk", self.glibc_path)
        self.assertEqual(report["status"], "consistent")
        self.assertEqual(report["runtime_usage"], "not_observed")
        self.assertEqual(report["capacity"]["descriptors"]["sources"]["glibc_sdk"]["value"], 512)
        self.assertEqual(report["sdk_pipe_declarations"]["global_pipe_objects_max"]["sources"]["native_sdk"]["value"], 64)
        self.assertNotIn("system", report["sdk_pipe_declarations"]["global_pipe_objects_max"]["sources"])
        self.assertEqual(report["system_pipe_capacity"]["global_pipe_objects_max"]["sources"]["system"],
                         {"status": "declared", "value": 64})
        self.assertEqual(report["system_pipe_capacity"]["native_references_max"]["status"], "consistent")
        self.assertTrue(all(check["status"] == "consistent" for check in report["bindings"].values()))

    def test_system_pipe_limit_can_disagree_with_matching_sdks(self):
        self.fixtures()
        for sdk in (self.native["process_extensions"], self.threading["process_extensions"], self.glibc):
            sdk["independent_pipe_transfer"]["global_pipe_objects_max"] = 8
        self.save()
        report = self.run_audit("--threading-sdk", self.threading_path, "--glibc-sdk", self.glibc_path, expected=1)
        self.assertEqual(report["sdk_pipe_declarations"]["global_pipe_objects_max"]["status"], "consistent")
        self.assertEqual(report["system_pipe_capacity"]["global_pipe_objects_max"]["status"], "mismatch")

    def test_independent_files_descriptions_bind_all_sdks(self):
        self.fixtures(system_fd=256, system_descriptions=1280)
        self.save()
        report = self.run_audit("--threading-sdk", self.threading_path, "--glibc-sdk", self.glibc_path)
        self.assertEqual(report["status"], "consistent")
        self.assertEqual(report["runtime_usage"], "not_observed")
        row = report["capacity"]["file_descriptions_system"]
        self.assertEqual(row["status"], "consistent")
        self.assertTrue(all(source == {"status": "declared", "value": 1280} for source in row["sources"].values()))
        self.assertEqual(report["capacity"]["descriptors"]["sources"]["system"]["value"], 256)

    def test_files_description_mismatch_with_equal_fd_policy(self):
        self.fixtures(system_fd=256, system_descriptions=1280, sdk_descriptions=1024)
        self.save()
        report = self.run_audit("--threading-sdk", self.threading_path, "--glibc-sdk", self.glibc_path, expected=1)
        self.assertEqual(report["capacity"]["descriptors"]["status"], "consistent")
        self.assertEqual(report["capacity"]["file_descriptions_system"]["status"], "mismatch")
        self.assertEqual(report["bindings"]["threading_sdk_profile_sha256"]["status"], "mismatch")
        self.assertEqual(report["bindings"]["glibc_sdk_profile_sha256"]["status"], "mismatch")

    def test_legacy_system_pipe_limit_is_not_inferred_from_sdk(self):
        self.fixtures(legacy=True)
        self.save()
        report = self.run_audit()
        self.assertEqual(report["sdk_pipe_declarations"]["global_pipe_objects_max"]["sources"]["native_sdk"]["value"], 8)
        row = report["system_pipe_capacity"]["global_pipe_objects_max"]
        self.assertEqual(row["status"], "incomplete")
        self.assertEqual(row["sources"]["system"], {"status": "not_declared"})

    def test_partial_system_pipe_policy_is_incomplete(self):
        self.fixtures()
        del self.system["resource_capacity"]["pipes"]["native_references_max"]
        self.save()
        report = self.run_audit(expected=2)
        self.assertEqual(report["system_pipe_capacity"]["native_references_max"]["status"], "incomplete")

    def test_disagreeing_sdk_pipe_policy_is_detected(self):
        self.fixtures()
        self.native["resource_capacity"]["pipes"]["global_pipe_objects_max"] = 8
        self.save()
        report = self.run_audit(expected=1)
        row = report["system_pipe_capacity"]["global_pipe_objects_max"]
        self.assertEqual(row["status"], "mismatch")
        self.assertEqual(row["sources"]["native_sdk_policy"], {"status": "declared", "value": 8})

    def test_native_plus_system_and_optional_inputs_omitted(self):
        self.fixtures(system_fd=256)
        self.save()
        report = self.run_audit()
        self.assertEqual(report["omitted_optional_inputs"], ["threading_sdk", "glibc_sdk"])
        self.assertEqual(report["capacity"]["descriptors"]["sources"]["system"]["value"], 256)

    def test_mismatched_profiles_and_file_capacity(self):
        self.fixtures(sdk_fd=256)
        self.save()
        report = self.run_audit("--threading-sdk", self.threading_path, "--glibc-sdk", self.glibc_path, expected=1)
        self.assertEqual(report["capacity"]["file_handles_per_session"]["status"], "mismatch")
        self.assertEqual(report["bindings"]["threading_sdk_profile_sha256"]["status"], "mismatch")
        self.assertEqual(report["bindings"]["glibc_sdk_profile_sha256"]["status"], "mismatch")

    def test_native_hash_catches_equal_policy_with_other_bytes(self):
        self.fixtures()
        self.save()
        self.native["runtime_model"] = "changed"
        write_json(self.native_path, self.native)
        report = self.run_audit(expected=1)
        self.assertEqual(report["capacity"]["descriptors"]["status"], "consistent")
        self.assertEqual(report["bindings"]["native_manifest_sha256"]["status"], "mismatch")

    def test_missing_and_bad_values_are_not_zero_or_default(self):
        self.fixtures()
        self.save()
        self.glibc["resource_capacity"]["system_threads"] = True
        del self.glibc["resource_capacity"]["virtual_memory"]["anonymous_fragments"]
        write_json(self.glibc_path, self.glibc)
        report = self.run_audit("--glibc-sdk", self.glibc_path, expected=2)
        self.assertEqual(report["status"], "incomplete")
        self.assertEqual(report["capacity"]["system_threads"]["sources"]["glibc_sdk"], {"status": "invalid"})
        self.assertEqual(report["capacity"]["virtual_memory.anonymous_fragments"]["sources"]["glibc_sdk"],
                         {"status": "not_declared"})

    def test_newer_policy_has_no_inferred_meaning(self):
        self.fixtures()
        self.save()
        self.threading["resource_capacity"]["version"] = 2
        write_json(self.threading_path, self.threading)
        report = self.run_audit("--threading-sdk", self.threading_path, expected=2)
        self.assertEqual(report["capacity"]["descriptors"]["sources"]["threading_sdk"],
                         {"status": "unsupported_policy_version"})

    def test_duplicate_manifest_member_is_rejected(self):
        self.fixtures()
        self.save()
        self.system_path.write_text('{"build_id": "first", "build_id": "second"}')
        result = subprocess.run(
            [sys.executable, str(ROOT / "scripts/resource_capacity_audit.py"),
             "--system", self.system_path, "--native-sdk", self.native_path],
            capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("duplicate JSON member", result.stderr)
        self.assertEqual(result.stdout, "")

    def test_sdk_role_and_in_progress_glibc_fail(self):
        self.fixtures()
        self.glibc["status"] = "building"
        self.save()
        report = self.run_audit("--glibc-sdk", self.glibc_path, "--threading-sdk", self.glibc_path, expected=1)
        self.assertEqual(report["bindings"]["glibc_sdk_build_status"]["status"], "mismatch")
        self.assertEqual(report["bindings"]["threading_sdk_role"]["status"], "mismatch")


if __name__ == "__main__":
    unittest.main()
