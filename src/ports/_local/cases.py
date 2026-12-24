# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Real CLI cases. xsh runs one command at a time, dash reports each child's status."""
import bz2
from functools import cache
import importlib.util
from hashlib import sha256, sha512
from pathlib import Path
import re
import subprocess
import tempfile

from process_smoke import command
from xypm_format import require
from xypm_image import Disk

binary = bytes(range(256)) * 137 + b"XOS\x00test\r\n" * 41
html = (b"<h1>XylophoneOS</h1>\n<p><strong>notes</strong> &amp; <del>draft</del> "
        b"with <code>a &lt; b</code>.</p>\n")
photo = b"P6\n32 16\n255\n" + (bytes([200, 40, 30]) * 16 + bytes([20, 60, 220]) * 16) * 16
puzzle = "530070000600195000098000060800060003400803001700020006060000280000419005000080079"
solution = "534678912672195348198342567859761423426853791713924856961537284287419635345286179"


@cache
def port_cases(port):
    """Use a port's optional test file for its commands, inputs and output checks."""
    require(re.fullmatch("[a-z][a-z0-9_]*", port), "invalid port id")
    source = Path(__file__).resolve().parents[1] / port / "guest_cases.py"
    if not source.is_file():
        return None
    spec = importlib.util.spec_from_file_location(port + "_guest_cases", source)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def cases(port, folder):
    module = port_cases(port)
    if module:
        return module.cases(folder)
    a, b = ("/usr/share/sbase_check/" + name + ".txt" for name in ("left", "right"))
    check = f"{a}: OK\n{b}: OK\n"
    note = b"local ports: user file\n"
    fruit = "/usr/share/sbase_text/fruit.csv"
    return {
        "figlet": [
            ("figlet XOS", 0, "__  _____  ____", "|_| |___) |"),
            ("figlet -f digital XOS", 0, "+-+-+-+\n|X|O|S|\n+-+-+-+"),
            ("figlet -f nonexistent XOS", 1, "nonexistent: Unable to open font file"),
        ],
        "qrencode": [
            ("qrencode XOS", 0, "##############  ##########  ##############"),
            (f"qrencode -t SVG --svg-path --rle -o {folder}/qr.svg XOS", 0),
            ("qrencode -t ASCII -l Z XOS", 1, "Invalid level: Z"),
            (f"qrencode -t PNG -o {folder}/qr.png XOS", 1, "PNG output is disabled"),
        ],
        "md4c": [
            ("md2html --github /usr/share/md4c/demo.md", 0, html.decode()),
            (f"md2html --github -o {folder}/demo.html /usr/share/md4c/demo.md", 0),
            ("md2html /missing.md", 1, "Cannot open /missing.md."),
        ],
        "tree": [
            ("tree -J -n /usr/share/tree/doc", 0, '"name":"tree.1"', '"name":"xml.dtd"',
             '"directories":1,"files":2'),
            ("tree -L 0", 1, "Invalid level, must be greater than 0."),
            ("tree /missingdir", 2, "error opening dir"),
        ],
        "bzip2": [
            (f"bzip2 -1kv {folder}/bz.dat", 0, "saved"),
            (f"bzip2 -tv {folder}/bz.dat.bz2", 0, ": ok"),
            (f"bzip2 -1k {folder}/bz.dat", 1, "already exists"),
            (f"bzip2 -dkfv {folder}/bz.dat.bz2", 0, ": done"),
            (f"bzip2 -t {folder}/bad.bz2", 2, "bad magic number"),
            (f"bzip2 -dk {folder}/bad.bz2", 2, "is not a bzip2 file"),
        ],
        "brotli": [
            (f"brotli -nv -q 3 -o {folder}/out.br {folder}/br.dat", 0, "Compressed"),
            (f"brotli -tv {folder}/out.br", 0, "Decompressed"),
            (f"brotli -d -nv -o {folder}/br.out {folder}/out.br", 0, "Decompressed"),
            (f"brotli -n -q 3 -o {folder}/out.br {folder}/br.dat", 1, "File exists"),
            (f"brotli -t {folder}/bad.br", 1, "corrupt input"),
            (f"brotli -d -o {folder}/invalid {folder}/bad.br", 1, "corrupt input"),
        ],
        "one_true_awk": [
            ("awk --csv -f /usr/share/awk/total.awk /usr/share/awk/sales.csv", 0,
             "mallets, pair: 24\nstand: 18\n2 items, total 42"),
            (f"awk -f {folder}/group.awk {folder}/marks.txt", 0, "red 14 blue 5"),
            ("awk -f /missing.awk", 2, "can't open file /missing.awk"),
        ],
        "duktape": [
            ("duk /usr/share/duktape/notes.js", 0,
             "C4=262 D4=294 E4=330 F4=349 G4=392 A4=440 B4=494 C5=523 Hz"),
            (f"duk {folder}/test.js", 0, "answer=42"),
            (f"duk {folder}/bad.js", 1, "SyntaxError: empty expression"),
            ("duk /missing.js", 1, "failed to open source file: /missing.js"),
        ],
        "kudoku": [
            (f"kudoku {puzzle}", 0, solution),
            ("kudoku 123", 2, "expected 81 cells"),
            ("kudoku 6" + puzzle[1:], 1, "no solution"),
        ],
        "tinyxxd": [
            ("tinyxxd -p -l 4 /usr/bin/tinyxxd", 0, "7f454c46"),
            (f"tinyxxd -p {folder}/bytes.bin {folder}/dump.hex", 0),
            (f"tinyxxd -r -p {folder}/dump.hex {folder}/round.bin", 0),
            ("tinyxxd -p /missing.bin", 2, "missing.bin"),
        ],
        "befunge": [
            ("bef -q /usr/share/befunge/hello.bf", 0, "XOS!\n"),
            ("bef -q /usr/share/befunge/multiply.bf", 0, "42 "),
            ("bef -q /missing.bf", 1, "couldn't open"),
        ],
        "sbase_check": [
            (f"cmp {a} {b}", 1, "differ: byte 7, line 2"),
            ("cmp -s /user.txt /user.txt", 0),
            (f"cmp {a} /missing.txt", 2, "/missing.txt"),
            (f"comm -12 {a} {b}", 0, "alpha\ngamma\n"),
            (f"comm -13 {a} {b}", 0, "delta\n"),
            (f"comm {a} /missing.txt", 1, "/missing.txt"),
            ("sha256sum -c /usr/share/sbase_check/sha256.txt", 0, check),
            ("sha512sum -c /usr/share/sbase_check/sha512.txt", 0, check),
            ("sha256sum /user.txt", 0, sha256(note).hexdigest() + "  /user.txt"),
            ("sha512sum /user.txt", 0, sha512(note).hexdigest() + "  /user.txt"),
            ("sha256sum /missing.txt", 1, "open", "/missing.txt"),
            ("sha512sum /missing.txt", 1, "open", "/missing.txt"),
            (f"sha256sum -c {a}", 1, "3 lines are improperly formatted"),
            (f"sha512sum -c {a}", 1, "3 lines are improperly formatted"),
        ],
        "sbase_text": [
            (f"grep -n ^apple {fruit}", 0, "2:apple,4\n3:apple,4"),
            (f"grep -c orange {fruit}", 1, "\n0\n"),
            ("grep lime /missing.csv", 2, "fopen /missing.csv:"),
            (f"sort -u {fruit}", 0, "apple,4\nlime,8\npear,2"),
            (f"sort -c {fruit}", 1, "disorder", "apple,4"),
            ("sort /missing.csv", 2, "fopen /missing.csv:"),
            (f"uniq -d {fruit}", 0, "apple,4"),
            (f"uniq -u {fruit}", 0, "pear,2\nlime,8"),
            ("uniq /missing.csv", 1, "fopen /missing.csv:"),
            (f"cut -d , -f 1 {fruit}", 0, "pear\napple\napple\nlime"),
            (f"cut -f 0 {fruit}", 1, "bad list value"),
            (f"sed s/apple/plum/g {fruit}", 0, "pear,2\nplum,4\nplum,4\nlime,8"),
            ("sed -n 1p /missing.csv", 1, "fopen /missing.csv:"),
            (f"rev {fruit}", 0, "2,raep\n4,elppa\n4,elppa\n8,emil"),
            ("rev /missing.csv", 1, "fopen /missing.csv:"),
        ],
        "jpeg": [
            (f"cjpeg -quality 95 -outfile {folder}/photo.jpg {folder}/photo.ppm", 0),
            (f"djpeg -ppm -outfile {folder}/round.ppm {folder}/photo.jpg", 0),
            (f"jpegtran -rotate 90 -outfile {folder}/turn.jpg {folder}/photo.jpg", 0),
            (f"djpeg -ppm -outfile {folder}/turn.ppm {folder}/turn.jpg", 0),
            (f"cjpeg -outfile {folder}/badout.jpg {folder}/bad.jpg", 1, "Unrecognized input file format"),
            (f"djpeg -outfile {folder}/err.ppm {folder}/bad.jpg", 1, "Not a JPEG file"),
            (f"jpegtran -outfile {folder}/err.jpg {folder}/bad.jpg", 1, "Not a JPEG file"),
        ],
        "jp2a": [
            (f"jp2a --size=16x4 --chars=0123456789 {folder}/photo.jpg", 0,
             "3333333322222222\n" * 4),
            (f"jp2a --size=16x4 --chars=0123456789 --flipx --border --output={folder}/art.txt {folder}/photo.jpg", 0),
            (f"jp2a --size=16x4 {folder}/bad.jpg", 1, "Not a JPEG file"),
            (f"jp2a --size=0x4 {folder}/photo.jpg", 1, "Invalid width or height specified"),
        ],
        "sqlite": [
            (f"sqlite3 -batch -init /usr/share/sqlite/notes.sql {folder}/test.db .quit", 0,
             "A4|440\nC5|523\nE5|659"),
            (f"sqlite3 -batch -init {folder}/check.sql {folder}/test.db .quit", 0,
             "rollback=1622", "ok"),
            (f"sqlite3 -batch {folder}/test.db .tables", 0, "notes"),
            (f"sqlite3 -batch {folder}/test.db nonsense", 1, "syntax error"),
        ] + ([("sqlite3 -batch -init /dash/check.sql /xsh/test.db .quit", 0,
               "rollback=1622", "ok")] if folder == "/dash" else []),
    }[port]


def fixtures(phase, disk, ports):
    inputs = {
        "bzip2": {"bz.dat": binary, "bad.bz2": b"not compressed\n"},
        "brotli": {"br.dat": binary, "bad.br": b"\xff\xff"},
        "one_true_awk": {"marks.txt": b"red 3\nblue 5\nred 11\nother x\n",
                         "group.awk": b'/^[a-z]+ [0-9]+$/ {s[$1]+=$2}\nEND {print "red",s["red"],"blue",s["blue"]}\n'},
        "duktape": {"bad.js": b"var x = ;\n",
                    "test.js": b"""var a=JSON.parse('{"items":[6,7]}'); console.log("answer="+a.items.reduce(function(a,b){return a*b;}));\n"""},
        "tinyxxd": {"bytes.bin": binary},
        "jpeg": {"photo.ppm": photo, "bad.jpg": b"text\n"},
        "sqlite": {"check.sql": b""".bail on
.mode list
BEGIN;
UPDATE notes SET hz=1;
ROLLBACK;
SELECT 'rollback=' || sum(hz) FROM notes;
PRAGMA integrity_check;
"""},
    }
    if "jp2a" in ports:
        require("jpeg" in ports and ports.index("jpeg") < ports.index("jp2a"),
                "run jpeg before jp2a to generate the test image")
    folder = "/" + phase
    with tempfile.TemporaryDirectory() as tmp, Disk(disk, tmp) as fat:
        fat.command("mkdir", folder)
        for port in ports:
            files = dict(inputs.get(port, {}))
            module = port_cases(port)
            if hasattr(module, "fixtures"):
                files.update(module.fixtures(folder))
            if phase == "dash":
                lines = []
                for index, (line, *_) in enumerate(cases(port, folder)):
                    lines.extend([f"printf 'case_{index} start\\n'", "/usr/bin/" + line,
                                  f"""printf 'case_{index} end %s\\n' "$?" """.rstrip()])
                files[port + ".sh"] = ("\n".join(lines) + "\n").encode()
            for name, data in files.items():
                path = Path(tmp) / name
                path.write_bytes(data)
                fat.command("import", folder + "/" + name, path)
        fat.command("sync")


def exercise(phase, guest, ports, xsh):
    results = []
    for port in ports:
        print(phase, port, flush=True)
        if phase == "dash":
            row = command(guest, f"dash /dash/{port}.sh", b"xsh> ", timeout=600)
            require(re.search(rb"\[wait\] pid=\d+ kind=exited code=0\n", row), repr(row))
        for index, (line, status, *markers) in enumerate(cases(port, "/" + phase)):
            if phase == "xsh":
                xsh(guest, "/usr/bin/" + line, status, markers)
            else:
                body = row.split(f"case_{index} start\n".encode(), 1)
                require(len(body) == 2, f"missing command: {line}")
                body = body[1].split(f"case_{index} end ".encode(), 1)
                require(len(body) == 2 and body[1].splitlines()[0] == str(status).encode(),
                        f"wrong status: {line}: {body!r}")
                for marker in markers:
                    require(marker.encode() in body[0], f"{line}: {body[0]!r}")
            results.append({"guest_command": "/usr/bin/" + line, "status": status, "markers": markers})
    return results


def check_files(phase, disk, ports):
    results = {}
    with tempfile.TemporaryDirectory() as tmp, Disk(disk, tmp, read_only=True) as fat:
        def read(name):
            data = fat.export("/" + phase + "/" + name).read_bytes()
            results[name] = {"bytes": len(data), "sha256": sha256(data).hexdigest()}
            return data

        def absent(name):
            require(fat.info("/" + phase + "/" + name) is None, "unexpected file: " + name)
            results[name] = {"absent": True}

        for port in ports:
            module = port_cases(port)
            if hasattr(module, "check_files"):
                module.check_files(phase, read, absent)
        if "qrencode" in ports:
            require(sha256(read("qr.svg")).hexdigest() ==
                    "b3770d7e6af31b8c36960bceb63a63a38e70b7054c72f64fb79382d50868c428", "SVG mismatch")
            absent("qr.png")
        if "md4c" in ports:
            require(read("demo.html") == html, "Markdown rendering mismatch")
        if "bzip2" in ports:
            packed = read("bz.dat.bz2")
            require(bz2.decompress(packed) == read("bz.dat") == binary, "bzip2 round trip")
            absent("bad")
        if "brotli" in ports:
            decoded = subprocess.check_output(["brotli", "-d", "-c"], input=read("out.br"))
            require(decoded == read("br.out") == read("br.dat") == binary, "Brotli round trip")
            absent("invalid")
        if "tinyxxd" in ports:
            require(bytes.fromhex(read("dump.hex").decode()) == read("round.bin") == binary,
                    "hex round trip")
        if "jpeg" in ports:
            # Deterministic host reference from the same IJG 10 source.
            for name, digest in {
                "photo.jpg": "b7d275318ac899ae85e138701ecab9ea7f00e7fbc5d363e7e10ebd11c762fad3",
                "turn.jpg": "29a84944b008e64f8bb59415554314bd903a44d24fa7f8f050baa956c3f83980",
                "round.ppm": "5062a766129819072ada5c1603104b8a660adf6c67325f328add3dd3318adf95",
                "turn.ppm": "44cd46337b20c4e6b3515683f2b8d85735f70b36a04f63852e6c41905b290d8c",
            }.items():
                require(sha256(read(name)).hexdigest() == digest, "IJG mismatch: " + name)
        if "jp2a" in ports:
            edge = b"+----------------+\n"
            require(read("art.txt") == edge + b"|2222222233333333|\n" * 4 + edge, "jp2a output")
        if "sqlite" in ports:
            import sqlite3
            db = sqlite3.connect(":memory:")
            try:
                db.deserialize(read("test.db"))
                require(db.execute("PRAGMA integrity_check").fetchall() == [("ok",)], "integrity")
                require(db.execute("SELECT * FROM notes ORDER BY hz").fetchall() ==
                        [("A4", 440), ("C5", 523), ("E5", 659)], "persisted database mismatch")
            finally:
                db.close()
            absent("test.db-journal")
    return results
