#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the XOS offline backend alongside a configured software WebCore graph."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import tarfile
from tempfile import TemporaryDirectory

import compile_webcore
import link_local_page as link
from archive_member_map import read_archive
from xypm_sdk_profile import digest_value, metadata_snapshot, relative_file, target_object

platform = link.page / 'offline_platform'
sources = ('certificate_coder.cpp', 'graphics_layer.cpp', 'offline_cookies.cpp', 'offline_fonts.cpp',
           'offline_loader.cpp', 'public_suffix.cpp', 'public_suffix_store.cpp')
headers = ('public_suffix.hpp', 'page_options.hpp', 'offline_fonts.hpp')
qt_lock = link.webkit.parent / 'qt6/source_lock.json'
font_name = 'DEJAVU.TTF'
font_sha256 = '7da195a74c55bef988d0d48f9508bd5d849425c1770dba5d7bfc6ce9ed848954'
vendor_files = {
    'psl_data.cpp': 'f5329f4ea59693b8af09ae8b672ad030cee4462f922ee47b90ffdab2920d4ab9',
    'src/lookup_string_in_fixed_set.c': 'f7837e035486e6fc62fd897525f2f7abd8d8b50c4c696ba686205ebaace0bbc5',
}
notices = {'PSL-LICENSE.txt': 'notices/public_suffix_list.txt',
           'src/LICENSE.chromium': 'notices/lookup_string_in_fixed_set.txt'}
library_name = 'libclarke_offline.a'
manifest_name = 'offline_platform.json'
graph_keys = ('sdk_profile_sha256', 'sdk_manifest_sha256', 'sdk_tree_sha256', 'source_archive_sha256',
              'configure_receipt_sha256', 'prepared_source_manifest_sha256', 'cmake_config_header_sha256',
              'software_lock_sha256', *link.graph_files.values())


def source_inputs(inputs):
    qt, digest = metadata_snapshot(qt_lock)
    return {
        'builder_sha256': inputs.bind(Path(__file__)),
        'link_recipe_sha256': inputs.bind(Path(link.__file__)),
        'compiler_recipe_sha256': inputs.bind(Path(compile_webcore.__file__)),
        'compiler_wrapper_sha256': inputs.bind(link.webkit / 'icu/xos-compiler'),
        'qt_lock_sha256': inputs.bind(qt_lock, digest),
        'qtbase_archive_sha256': qt['sha256'],
        'qtbase_version': qt['version'],
        'font_sha256': font_sha256,
        'font_notice_sha256': inputs.bind(qt_lock.parent / 'licenses/gui/src/3rdparty/wasm/DEJAVU-LICENSE'),
        'qtbase_files': {**vendor_files, **{source: inputs.bind(platform / target)
                                            for source, target in notices.items()}},
        'sources': {name: inputs.bind(platform / name) for name in (*sources, *headers)},
    }


def extract_lookup(archive, destination, expected, inputs, *, font=None):
    inputs.bind(archive, expected['qtbase_archive_sha256'])
    prefix = f"qtbase-everywhere-src-{expected['qtbase_version']}/src/3rdparty/"
    wanted = {prefix + 'libpsl/' + name: name for name in expected['qtbase_files']}
    checksums = dict(expected['qtbase_files'])
    if font is not None:
        wanted[prefix + 'wasm/DejaVuSans.ttf'] = font_name
        wanted[prefix + 'wasm/DEJAVU-LICENSE'] = 'DEJAVU-LICENSE'
        checksums.update({font_name: expected['font_sha256'], 'DEJAVU-LICENSE': expected['font_notice_sha256']})
    found = set()
    with tarfile.open(archive, 'r|xz') as package:
        for member in package:
            name = wanted.get(member.name)
            if not name:
                continue
            if name in found or not member.isfile() or not 0 < member.size <= 1024 * 1024:
                raise ValueError('Unexpected QtBase libpsl member: ' + name)
            with package.extractfile(member) as source:
                contents = source.read()
            checksum = checksums[name]
            if sha256(contents).hexdigest() != checksum:
                raise ValueError('Changed QtBase libpsl member: ' + name)
            if name in vendor_files or name == font_name:
                output = font if name == font_name else destination / name
                output.parent.mkdir(exist_ok=True, parents=True)
                output.write_bytes(contents)
                inputs.bind(output, checksum)
            found.add(name)
    if found != set(wanted.values()):
        raise ValueError('Incomplete QtBase libpsl input')


def inspect_library(library, objects, inputs):
    names = [name + '.o' for name in sources]
    if set(objects) != set(names):
        raise ValueError('Unexpected offline platform objects')
    with read_archive(library) as archive:
        if list(archive) != names:
            raise ValueError('Unexpected offline platform archive order')
        for name in names:
            info = objects[name]
            if (type(info['exit']) is not int or info['exit'] != 0
                    or type(info['dependency_count']) is not int or info['dependency_count'] <= 0
                    or archive.member_digest(name) != info['sha256']):
                raise ValueError('Offline platform object differs: ' + name)
            digest_value(info['dependency_sha256'], 'platform headers')
            target_object(archive.prefix(name, 64), name)
        digest = inputs.bind(library, archive.archive_digest())
    return {'sha256': digest, 'bytes': library.stat().st_size, 'members': len(names)}


def verify_platform(target, archive, inputs):
    path = relative_file(target, manifest_name)
    receipt, digest = metadata_snapshot(path)
    inputs.bind(path, digest)
    code = receipt['archive_command']['exit']
    if receipt['status'] != 'offline_platform_built' or type(code) is not int or code != 0:
        raise ValueError('Expected a complete offline platform build')
    if receipt['link_recipe_sha256'] != archive['link_recipe_sha256']:
        raise ValueError('Offline platform and engine archive use different link recipes')
    for name, expected in source_inputs(inputs).items():
        if expected != receipt[name]:
            raise ValueError('Offline platform input differs: ' + name)
    for name in graph_keys:
        key = 'software_source_lock_sha256' if name == 'software_lock_sha256' else name
        if archive[key] != receipt[name]:
            raise ValueError('Offline platform graph differs: ' + name)
    for name in ('g++', 'ar', 'as', 'ld', 'nm'):
        tool = 'x86_64-elf-' + name
        if archive['target_tools'][tool] != receipt['target_tools'][tool]:
            raise ValueError('Offline platform compiler differs: ' + tool)
    library = relative_file(target, library_name)
    actual = inspect_library(library, receipt['objects'], inputs)
    if actual != receipt['library']:
        raise ValueError('Offline platform archive differs')
    font = inputs.bind(relative_file(target, font_name), font_sha256)
    return library, {'manifest_sha256': digest, 'library': actual, 'font_sha256': font}


def verify_linked(target, linked, archive):
    if not target:
        if 'offline_platform' in linked or library_name in linked.get('link_order', ()):
            raise ValueError('The offline platform build is required for this ELF')
        return None
    inputs = link.input_set()
    _, expected = verify_platform(target, archive, inputs)
    order = linked['link_order']
    engine = [*link.engine_names, library_name]
    if (linked.get('offline_platform') != expected or type(order) is not list
            or any(order.count(name) != 1 for name in engine)
            or order[order.index(engine[0]):order.index(library_name) + 1] != engine):
        raise ValueError('Different offline platform in link receipt')
    inputs.recheck()
    return expected


def build(args, receipt):
    inputs = link.input_set()
    receipt.update(source_inputs(inputs))
    _, expected, _ = link.configured_graph(args, inputs, receipt)
    binding, tools = link.bind_sdk(args.sdk_kit, expected, inputs, receipt)
    if receipt['sdk_tree_sha256'] != expected['sdk_tree_sha256']:
        raise ValueError('Configured kit differs from the target')
    env, _ = link.clean_build_environment(os.environ)
    env['LC_ALL'] = 'C'
    with TemporaryDirectory(dir=args.output) as name:
        temporary = Path(name)
        vendor = temporary / 'libpsl'
        font = temporary / font_name
        extract_lookup(args.qtbase_archive, vendor, receipt, inputs, font=font)
        receipt['status'] = 'compile_failed'
        objects = compile_webcore.compile_units(
            args.build, args.sdk_kit / 'sdk/sysroot', binding, tools,
            [platform / name for name in sources], temporary, args.output, inputs, receipt, env,
            extra_flags=('-I', vendor), required_headers={'public_suffix.cpp': [vendor / name for name in vendor_files]})
        receipt['status'] = 'archive_failed'
        library = temporary / library_name
        receipt['archive_command'] = link.run_logged(
            [tools['ar'], 'rcsD', library, *objects], env, args.output / 'archive.log')
        if receipt['archive_command']['exit']:
            raise RuntimeError('Offline platform archive failed')
        receipt['status'] = 'verification_failed'
        receipt['library'] = inspect_library(library, receipt['objects'], inputs)
        inputs.recheck()
        font.rename(args.output / font.name)
        library.rename(args.output / library.name)
    receipt['status'] = 'offline_platform_built'


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ('qtbase-archive', 'sdk-kit', 'prepared', 'build', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    args = parser.parse_args()
    if any(args.output.resolve().is_relative_to(p.resolve()) for p in (args.sdk_kit, args.prepared, args.build)):
        parser.error('Choose a fresh output outside the SDK, source and Ninja graph')
    args.output.mkdir(parents=True, exist_ok=False)
    receipt = {'status': 'preflight_failed', 'guest': 'not_run'}
    try:
        build(args, receipt)
    except (ValueError, OSError, KeyError, RuntimeError, subprocess.CalledProcessError, tarfile.TarError) as error:
        parser.exit(1, f"{receipt['status']}: {error}\n")
    finally:
        (args.output / manifest_name).write_text(json.dumps(receipt, sort_keys=True, indent=2) + '\n')


if __name__ == '__main__':
    main()
