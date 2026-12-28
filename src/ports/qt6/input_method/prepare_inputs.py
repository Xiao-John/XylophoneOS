#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Prepare and verify the offline PinyinIME runtime sources and Chinese font."""
import argparse
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
import tempfile

port = Path(__file__).resolve().parent
lock_path = port / "source_lock.json"
lock = json.loads(lock_path.read_bytes())
engine = lock["engine"]
font = lock["font"]
headers = ("atomdictbase dictbuilder dictdef dictlist dicttrie lpicache matrixsearch "
           "mystdlib ngram searchutility spellingtable spellingtrie splparser utf16char utf16reader").split()
sources = "dictlist dicttrie lpicache matrixsearch mystdlib ngram searchutility spellingtrie splparser utf16char".split()
members = (["include/" + name + ".h" for name in headers] +
           ["share/" + name + ".cpp" for name in sources] + ["data/dict_pinyin.dat"])
prepared_names = set(members) | set(lock["notices"]) | {"data/mobius_hans.ttf"}


def verified(path, digest):
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Expected a regular file: {path.name}")
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"SHA-256 mismatch: {path.name}")
    return data


def verify_local():
    for path, digest in {**lock["notices"], **engine["patches"]}.items():
        verified(port / path, digest)


def extract_engine(archive, output, patch):
    """Use only the third-party C++ decoder and the shipped binary dictionary."""
    wanted = {engine["directory"] + name: name for name in members}
    wanted[engine["directory"] + "NOTICE"] = "licenses/pinyinime_notice.txt"
    with tarfile.open(fileobj=BytesIO(verified(archive, engine["sha256"])), mode="r:xz") as source:
        for item in source:
            if item.name not in wanted:
                continue
            if not item.isfile():
                raise ValueError("Expected an upstream PinyinIME source file")
            target = output / wanted.pop(item.name)
            target.parent.mkdir(exist_ok=True, parents=True)
            target.write_bytes(source.extractfile(item).read())
    if wanted:
        raise ValueError("Incomplete PinyinIME source archive")
    verified(output / "licenses/pinyinime_notice.txt", lock["notices"]["licenses/pinyinime_notice.txt"])
    shutil.copyfile(port / "licenses/noto_sans_sc_ofl.txt", output / "licenses/noto_sans_sc_ofl.txt")
    for name, digest in engine["patches"].items():
        subprocess.run([patch, "-p1", "-F0", "-f"], cwd=output, check=True, input=verified(port / name, digest))
    return verified(output / "data/dict_pinyin.dat", engine["dictionary_sha256"])


def repertoire(dictionary):
    # SpellingTrie::load_spl_trie followed by DictList::load_list. Read the
    # shipped single-character table and every lemma instead of a sample list.
    width, count = struct.unpack_from("<II", dictionary)
    offset = 13 + width * count
    singles, *indices = struct.unpack_from("<19I", dictionary, offset)
    start = offset + 19 * 4
    single_text = dictionary[start:start + 2 * singles].decode("utf-16-le")
    start += 4 * singles  # UTF-16 characters then 16-bit spelling IDs
    lemmas = dictionary[start:start + 2 * indices[8]].decode("utf-16-le")
    characters = set(map(ord, single_text + lemmas)) - {0}
    if len(characters) != 16462 or indices[-1] != 65101:
        raise ValueError("Unexpected PinyinIME lexicon")
    common = {ord(char) for high in range(0xa1, 0xf8) for low in range(0xa1, 0xff)
              for char in bytes([high, low]).decode("gb2312", errors="ignore")}
    # Include symbols as well as Han. In particular, FontTools uses Bopomofo
    # U+3105 to recognize simplified Chinese when recomputing code page bits.
    if len(common) != 7445 or not {0x3105, 0x4e2d, 0x6587} <= common:
        raise ValueError("Incomplete GB 2312 repertoire")
    punctuation = (set(range(0x20, 0x7f)) | set(range(0x3000, 0x3020)) |
                   set(range(0xff01, 0xff5f)) | set(map(ord, "·—…“”‘’￥")))
    return characters | common | punctuation


def subset_font(original, destination, codes):
    from importlib.metadata import version
    if "fonttools==" + version("fonttools") != font["tool"]:
        raise ValueError("Prepare fonts with " + font["tool"])
    from fontTools import subset
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont

    face = TTFont(BytesIO(verified(original, font["sha256"])), recalcTimestamp=False)
    if codes - face.getBestCmap().keys():
        raise ValueError("The upstream typeface lacks a required glyph")
    options = subset.Options()
    options.hinting = False
    options.layout_features = []
    options.name_IDs = list(range(18))
    options.name_languages = ["*"]
    options.drop_tables += ["BASE", "vhea", "vmtx"]
    sub = subset.Subsetter(options)
    sub.populate(unicodes=codes)
    sub.subset(face)
    instantiateVariableFont(face, {"wght": font["weight"]}, inplace=True)
    # Subsetting retains Unicode aliases for mirrored math glyphs such as
    # U+220B. Keep the mappings exactly equal to the declared repertoire.
    for table in face["cmap"].tables:
        for code in table.cmap.keys() - codes:
            del table.cmap[code]
    # Qt's FreeType backend uses OS/2 bit 18 for simplified-Chinese fallback.
    # Repertoire probes for other code pages can match isolated characters
    # here. Keep only Latin and simplified Chinese in this field.
    face["OS/2"].ulCodePageRange1 &= (1 << 18) | 1
    face["OS/2"].ulCodePageRange2 = 0
    # Keep the upstream copyright, authorship and license text. Give the
    # static subset its own family, style and PostScript names.
    family = font["family"]
    postscript = family.replace(" ", "") + "-Regular"
    names = {1: family, 2: "Regular", 3: "2.004;XOS;" + postscript, 4: family + " Regular",
             6: postscript, 16: family, 17: "Regular"}
    face["name"].names = [name for name in face["name"].names
                           if name.nameID not in names and name.nameID < 18]
    for key, value in names.items():
        face["name"].setName(value, key, 3, 1, 0x409)
    if "STAT" in face:
        del face["STAT"]
    face.recalcTimestamp = False
    face.save(destination)
    result = TTFont(destination)
    if (set(result.getBestCmap()) != codes or result["name"].getDebugName(1) != family
            or result["OS/2"].usWeightClass != font["weight"] or "fvar" in result
            or not (result["OS/2"].ulCodePageRange1 & (1 << 18))
            or not all(result["name"].getDebugName(key) for key in (0, 13, 14))):
        raise ValueError("Unexpected static font output")


def inventory(root):
    files = {}
    for item in sorted(root.rglob("*")):
        name = item.relative_to(root).as_posix()
        if item.is_symlink() or not (item.is_file() or item.is_dir()):
            raise ValueError("Unexpected non-regular PinyinIME input")
        if item.is_dir() or name == "manifest.json":
            continue
        if name not in prepared_names:
            raise ValueError(f"Unrecognized PinyinIME input: {name}")
        files[name] = sha256(item.read_bytes()).hexdigest()
    if files.keys() != prepared_names:
        raise ValueError("Incomplete PinyinIME inputs")
    return files


def verify_inputs(root):
    verify_local()
    if root.is_symlink() or not root.is_dir():
        raise ValueError("Missing PinyinIME input directory")
    data = verified(root / "manifest.json", lock["prepared_manifest_sha256"])
    if json.loads(data) != {"version": 1, "files": inventory(root)}:
        raise ValueError("PinyinIME inputs differ from the prepared set")


def stage_inputs(source, target):
    """Return all paths to bind in the existing relocatable Mobius build."""
    verify_inputs(source)
    if target.resolve().is_relative_to(source.resolve()):
        raise ValueError("Use a staging directory outside the PinyinIME source tree")
    shutil.copytree(source, target, symlinks=True)
    verify_inputs(target)
    inputs = [port / name for name in ("prepare_inputs.py", "source_lock.json", "pinyin.cmake",
                                       "pinyin_context.hpp", "pinyin_context.cpp", "candidate_bar.hpp",
                                       *engine["patches"],
                                       *lock["notices"])]
    return inputs + [target / name for name in sorted(prepared_names | {"manifest.json"})]


def prepare(archive, upstream_font, output, patch):
    if output.exists() or output.is_symlink():
        raise ValueError("Choose a fresh output directory")
    verify_local()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".pinyin_", dir=output.parent) as temporary:
        temp = Path(temporary)
        dictionary = extract_engine(archive, temp, patch)
        codes = repertoire(dictionary)
        subset_font(upstream_font, temp / "data/mobius_hans.ttf", codes)
        record = {"version": 1, "files": inventory(temp)}
        (temp / "manifest.json").write_bytes((json.dumps(record, sort_keys=True, indent=2) + "\n").encode())
        verify_inputs(temp)
        temp.rename(output)
    print(f"PinyinIME and {font['family']} ready ({len(codes)} Unicode code points)")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--engine-archive", type=Path, required=True)
    parser.add_argument("--font", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--patch", default=shutil.which("gpatch") or "patch")
    args = parser.parse_args()
    prepare(args.engine_archive, args.font, args.output, args.patch)


if __name__ == "__main__":
    main()
