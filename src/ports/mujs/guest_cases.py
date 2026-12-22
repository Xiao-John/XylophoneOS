# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Transpose notes, execute file input and inspect two compiler views."""


def fixtures(folder):
    return {"sum.js": b"function add(a, b) { return a + b; }\nprint(add(18, 24));\n",
            "broken.js": b"var x = ;\n"}


def cases(folder):
    demo = "/usr/share/mujs/transpose.js"
    return [
        (f"mujs {demo} 2 C E G", 0, "D F# A"),
        (f"mujs {demo} -2 C E G", 0, "A# D F"),
        (f"mujs {demo} 3 H", 2, "unknown note: H"),
        (f"mujs {folder}/sum.js", 0, "42\n"),
        (f"mujs {folder}/broken.js", 1, "SyntaxError"),
        (f"mujs-pp -m {folder}/sum.js", 0, "function add", "print(add("),
        (f"mujs-pp -s {folder}/sum.js", 0, "add", "print"),
        (f"mujs-pp {folder}/broken.js", 1, "SyntaxError"),
    ]
