# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check wrapping, justification, mail quoting, and file-argument diagnostics."""


def fixtures(folder):
    return {"par_mail.txt": b"> Keep a copy of these notes\n> near the front door.\n\nReady.\n"}


def cases(folder):
    note = "/usr/share/par/note.txt"
    return [
        (f"par w24 -- {note}", 0, "The last train crosses\nthe river as the lights\ncome on.\n"),
        (f"par w16j -- {note}", 0, "The  last  train\ncrosses      the\nriver   as   the\nlights come on.\n"),
        (f"par w16q -- {folder}/par_mail.txt", 0,
         "> Keep a copy of\n> these notes\n> near the front\n> door.\n\nReady.\n"),
        (f"par w0 -- {note}", 1, "par error:", "<width> (0) <= <prefix> (0) + <suffix> (0)"),
        ("par w24 --", 1, "Expected one input file after --."),
        ("par w24 -- /par_missing.txt", 1, "Cannot open /par_missing.txt"),
    ]
