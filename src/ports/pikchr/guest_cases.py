# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Diagram rendering, dark mode, malformed diagrams and I/O errors."""


def cases(folder):
    sample = "/usr/share/pikchr/demo.pikchr"
    return [
        ("pikchr --version", 0, "pikchr 1.0 20250319161943"),
        (f"pikchr --svg-only {sample}", 0, 'viewBox="0 0 270.72 76.32"',
         ">XOS</text>", ">SVG</text>", "</svg>"),
        (f"pikchr --svg-only --dark-mode {sample}", 0, "stroke:rgb(255,255,255)", "</svg>"),
        ("pikchr --svg-only /usr/share/pikchr/broken.pikchr", 1, "ERROR: syntax error"),
        ("pikchr --svg-only /missing.pikchr", 1, 'cannot open "/missing.pikchr" for reading'),
    ]
