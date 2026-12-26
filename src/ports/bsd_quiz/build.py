#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the BSD quiz engine and supply two original reversible decks."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port


def build(ctx):
    src = ctx.source / "quiz"
    data = "/usr/share/bsd_quiz"
    header = (src / "pathnames.h.in").read_text()
    header = header.replace("@quiz_dir@/index", data + "/quiz_index.txt").replace("@pager@", "")
    (src / "pathnames.h").write_text(header)
    flags = ["-std=gnu11", "-D_GNU_SOURCE", "-Dlint", "-DNO_SETGID"]
    ctx.compile("quiz", [src / "quiz.c", src / "rxp.c"], flags=flags)
    for name in ("quiz_index.txt", "quiz_shapes.txt", "quiz_notes.txt", "quiz_answers.txt"):
        ctx.install(ctx.here / name, "usr/share/bsd_quiz/" + name)

    manual = ctx.work / "quiz.6"
    manual.write_text((src / "quiz.6.in").read_text().replace("@quiz_dir@", data))
    ctx.install(manual, "usr/share/man/man6/quiz.6")
    notices = ctx.work / "notices.txt"
    with notices.open("wb") as stream:
        for name in ("quiz.c", "rxp.c", "quiz.h", "pathnames.h.in"):
            text = (src / name).read_bytes()
            end = text.index(b"*/", text.index(b"Copyright (c)")) + 2
            stream.write(name.encode() + b"\n" + text[:end] + b"\n\n")
    ctx.license(ctx.source / "COPYING")
    ctx.license(notices)


if __name__ == "__main__":
    build_port(__file__, build)
