# SPDX-License-Identifier: Apache-2.0
"""Exercise macro selection, exit conventions and the non-replacing file mode."""
from xypm_format import require


def fixtures(folder):
    return {"unif_bad.h": b"#ifdef FLAG\nint unfinished;\n"}


def cases(folder):
    sample = "/usr/share/unifdef/example.h"
    output = f"{folder}/unif_out.h"
    return [
        (f"unifdef -s {sample}", 0, "COLOR\nLEVEL\n"),
        (f"unifdef -DCOLOR -DLEVEL=2 {sample}", 1, '#define SCREEN "color"\n#define LOG_DETAILS 1'),
        (f"unifdef -DOTHER {sample}", 0, "#ifdef COLOR", "#if LEVEL > 1"),
        (f"unifdef -x2 -UCOLOR -DLEVEL=3 -o {output} {sample}", 0),
        (f"unifdef -DCOLOR -o {output} {sample}", 2, "cannot replace existing file"),
        (f"unifdef -DFLAG {folder}/unif_bad.h", 2, "Premature EOF", "Output may be truncated"),
        ("unifdef /unif_missing.h", 2, "can't open /unif_missing.h"),
    ]


def check_files(phase, read, absent):
    require(read("unif_out.h") == b'#define SCREEN "mono"\n#define LOG_DETAILS 1\n',
            "unifdef output differs")
