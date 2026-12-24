# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Command line arguments, initialization, recursive calls and error exits."""


def fixtures(folder):
    return {"list.scm": b"""(display (map (lambda (x) (* x x)) '(2 3 4 5)))
(newline)
"""}


def cases(folder):
    script = "tinyscheme -1 /usr/share/tinyscheme/factorial.scm"
    return [
        (script + " 6", 0, "factorial(6) = 720"),
        (script + " 10", 0, "factorial(10) = 3628800"),
        (f"tinyscheme -1 {folder}/list.scm", 0, "(4 9 16 25)"),
        (script + " 21", 1, "expected an integer from 0 to 20"),
        ("tinyscheme -1 /missing.scm", 1, "Could not open file /missing.scm"),
        ("tinyscheme -1", 2, "Missing argument after -1"),
    ]
