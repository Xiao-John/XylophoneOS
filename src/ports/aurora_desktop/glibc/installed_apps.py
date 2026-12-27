# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Validate explicit MU3 package selections and produce immutable launch records."""
import re
import unicodedata

from xypm_format import fields, identifier, path_name, require, strict_json, verify_package

RESERVED = {"xos.mobius", "xos.notes", "friends.qt_demo", "xos.clarke", "xos.studio"}
LIMIT = 16


def display_text(value, limit):
    require(type(value) is str and 0 < len(value.encode("utf-8")) <= limit and
            all(unicodedata.category(ch) not in ("Cc", "Cf", "Cs") for ch in value),
            "Invalid application text")
    return value


def declaration(data, manifest):
    require(len(data) <= 4096, "Oversize application declaration")
    app = strict_json(data)
    fields(app, ("version", "id", "name", "executable", "argv", "icon"))
    require(type(app["version"]) is int and app["version"] == 1, "Unknown catalogue version")
    name = identifier(app["id"])
    require(name == manifest["id"] and name not in RESERVED and re.fullmatch("[a-z0-9_.]{1,63}", name),
            "App ID does not match its package or is reserved")
    label = display_text(app["name"], 64)
    require(label == label.strip(), "Surrounding whitespace in application name")
    executable = path_name(app["executable"])
    by_path = {item["path"]: item for item in manifest["files"]}
    require(executable.startswith("usr/bin/") and by_path.get(executable, {}).get("role") == "executable",
            "Application executable must belong to this package")
    require(type(app["argv"]) is list and len(app["argv"]) <= 7, "Invalid application argv")
    for argument in app["argv"]:
        display_text(argument, 127)
    icon = app["icon"]
    if icon is not None:
        require(icon == f"usr/share/{name}/mobius.rgba" and icon in by_path and
                by_path[icon]["role"] == "data" and by_path[icon]["size"] == 4096,
                "Invalid application icon")
    return app


def pin_package(path, profile, expected):
    data = bytearray()
    descriptions = []

    def collect(event, item, chunk):
        if not re.fullmatch(r"usr/share/[^/]+/mobius\.json", item["path"]):
            return
        if event == "begin":
            require(not descriptions and item["role"] == "data" and 0 < item["size"] <= 4096,
                    "Expected one bounded application declaration")
            descriptions.append(item)
        if event == "data":
            data.extend(chunk)

    package = verify_package(path, profile, expected, sink=collect)
    manifest = package["manifest"]
    require(descriptions and descriptions[0]["path"] == f"usr/share/{manifest['id']}/mobius.json",
            "Missing package-owned application declaration")
    app = declaration(bytes(data), manifest)
    members = {item["path"]: item for item in manifest["files"]}
    elf = members[app["executable"]]
    return dict(app, package=package["sha256"], revision=manifest["revision"],
                declaration=descriptions[0]["sha256"], declaration_bytes=len(data),
                elf=elf["sha256"], elf_bytes=elf["size"],
                icon_hash=members[app["icon"]]["sha256"] if app["icon"] else "")


def literal(text):
    # No package-controlled bytes form tokens, directives or comments.
    return '"' + "".join(f"\\x{byte:02x}" for byte in text.encode("utf-8")) + '"'


def generate(profile, selections, output):
    require(0 < len(selections) <= LIMIT, "Select 1 to 16 catalogue packages")
    approved = [pin_package(path, profile, digest) for path, digest in selections]
    require(len({entry["package"] for entry in approved}) == len(approved), "Duplicate package selection")
    lines = ["// Generated from verified MU3 inputs.", "#pragma once", "namespace mobius::catalog {",
             "inline constexpr char expected_profile[] = " + literal(profile["id"]) + ";",
             "inline constexpr approval approved[] = {"]
    for item in approved:
        args = ", ".join(map(literal, item["argv"]))
        values = [literal(item[k]) for k in ("id", "package", "name", "executable", "declaration", "elf", "icon_hash")]
        values += [str(item["revision"]), str(item["declaration_bytes"]), str(item["elf_bytes"]),
                   str(len(item["argv"])), "{" + args + "}"]
        lines.append("    {" + ", ".join(values) + "},")
    lines += ["};", "}"]
    output.write_text("\n".join(lines) + "\n", encoding="ascii")
    return [item["package"] for item in approved]
