# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""JSON streams, EOF-delimited numbers, comments and malformed input."""


def fixtures(folder):
    return {"broken.json": b'{"x":]}\n', "two.json": b'{"k":0}\n{"k":1}\n',
            "comment.json": b'/* track */ [7]\n', "scalar.json": b'-19.25',
            "large.json": b" " * 65534 + b'{"cross":true}'}


def cases(folder):
    notes = "/usr/share/yajl/notes.json"
    return [
        (f"json_verify -i {notes}", 0, "JSON is valid"),
        (f"json_verify -i {folder}/broken.json", 1, "JSON is invalid"),
        (f"json_verify -i {folder}/two.json", 1, "JSON is invalid"),
        (f"json_verify -s -i {folder}/two.json", 0, "JSON is valid"),
        (f"json_verify -c -i {folder}/comment.json", 0, "JSON is valid"),
        ("json_verify -i /missing.json", 1, "/missing.json:"),
        (f"json_reformat -m -i {notes}", 0, '{"notes":["C","E","G"],"octave":4,"rest":false}'),
        (f"json_reformat -m -i {folder}/scalar.json", 0, "-19.25"),
        (f"json_reformat -m -i {folder}/large.json", 0, '{"cross":true}'),
        (f"json_reformat -ms -i {folder}/two.json", 0, '{"k":0}\n{"k":1}'),
        (f"json_reformat -i {folder}/broken.json", 1, "parse error"),
        ("json_reformat -i /missing.json", 1, "/missing.json:"),
    ]
