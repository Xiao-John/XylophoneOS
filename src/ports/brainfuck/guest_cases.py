# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run packaged loops, inspect the tape and reject malformed programs."""


def fixtures(folder):
    return {"unclosed.bf": b"++[>+<\n"}


def cases(folder):
    samples = "/usr/share/brainfuck"
    return [
        ("bf -v", 0, "bf version 1.1.1 by Chen QingYu"),
        (f"bf {samples}/hello.bf", 0, "Hello World!"),
        (f"bf {samples}/xos.bf", 0, "XOS\n"),
        (f"bf -cd {samples}/test.bf", 0, "01 02 03 00 00", "^^"),
        (f"bf {folder}/unclosed.bf", 1, "Unmatched '[' at position 2"),
        ("bf /missing.bf", 1, "Can't open file", "/missing.bf"),
    ]
