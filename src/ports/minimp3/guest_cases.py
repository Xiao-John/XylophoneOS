# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Decode a generated A4 tone, verify its PCM and check failure paths."""
import io
import math
from pathlib import Path
import struct
import subprocess
import tempfile
import wave

from xypm_format import require


def fixtures(folder):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "tone.raw"
        target = source.with_suffix(".mp3")
        samples = (round(12000 * math.sin(2 * math.pi * 440 * i / 8000)) for i in range(1600))
        source.write_bytes(struct.pack("<1600h", *samples))
        subprocess.run(["lame", "--silent", "--noreplaygain", "-t", "-r", "-s", "8",
                        "--bitwidth", "16", "--signed", "--little-endian", "-m", "m",
                        "-b", "16", source, target], check=True)
        return {"tone.mp3": target.read_bytes(), "bad.mp3": b"text\n"}


def cases(folder):
    src = f"{folder}/tone.mp3"
    decode = f"minimp3 {src} - {folder}/tone.wav"
    return [
        (f"minimp3 -m 9 {src}", 0, "mp3/mpa file detected"),
        (decode, 0, "rate=8000 samples=2880"),
        (f"minimp3 {src} - {folder}/ref.pcm", 0, "samples=2880"),
        (f"minimp3 {src} {folder}/ref.pcm", 0, "max_diff=0"),
        (decode, 1, "File exists"),
        (f"minimp3 -m 9 {folder}/bad.mp3", 1, "not an mp3/mpa file"),
        (f"minimp3 {folder}/bad.mp3 - {folder}/invalid.wav", 1, "no audio samples"),
        ("minimp3 /missing.mp3", 1, "read function failed"),
    ]


def check_files(phase, read, absent):
    read("tone.mp3")
    with wave.open(io.BytesIO(read("tone.wav"))) as wav:
        require((wav.getnchannels(), wav.getsampwidth(), wav.getframerate(), wav.getnframes())
                == (1, 2, 8000, 2880), "WAV layout changed")
        pcm = wav.readframes(2880)
    require(pcm == read("ref.pcm"), "WAV and PCM differ")
    middle = struct.unpack("<2880h", pcm)[1200:2600]
    crossings = sum(a <= 0 < b for a, b in zip(middle, middle[1:]))
    rms = math.sqrt(sum(v * v for v in middle) / len(middle))
    require(76 <= crossings <= 78 and 7500 < rms < 8500, "unexpected tone")
    absent("invalid.wav")
