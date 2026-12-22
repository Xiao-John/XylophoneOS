# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bind WebP with its optional mux library to an XOS glibc C/C++ SDK."""

from hashlib import sha256
from pathlib import Path
import subprocess
import sys

port = Path(__file__).resolve().parent
root = port.parents[3]
sys.path.insert(0, str(root / 'scripts'))
from archive_member_map import read_archive
from build_glibc_program import verify_elf
from glibc_g1_probe import tool_identity
from xypm_format import canonical, require, sha_file
from xypm_sdk_profile import metadata_snapshot, relative_file, target_object, verify_profile

fixture = root / 'tests/fixtures/webkit/webp_mux.cpp'
wrapper = port.parent / 'icu/xos-compiler'
# Canonical {prefix-relative path: SHA-256} for the unmodified 1.6.0 headers
# in src/webp and sharpyuv. The mux installation adds only include/webp/mux.h.
header_digests = {
    False: 'd8584d8cca3d55c754ce107b0829f945d24418b1d972cd3f5143d56144622c1c',
    True: 'c8fdbede71e163b2771a96a1be636f94e40aee9b7351fe7bc00a49d0454013ed',
}
required_symbols = {
    'libwebp.a': {
        'WebPGetEncoderVersion', 'WebPGetDecoderVersion', 'WebPDecodeRGBA', 'WebPEncodeLosslessRGBA',
        'WebPConfigInitInternal', 'WebPPictureInitInternal', 'WebPPictureFree', 'WebPPictureImportRGBA',
        'WebPPictureImportRGBX', 'WebPEncode', 'WebPFree',
    },
    'libwebpdemux.a': {
        'WebPGetDemuxVersion', 'WebPDemuxInternal', 'WebPDemuxGetI', 'WebPDemuxGetChunk',
        'WebPDemuxReleaseChunkIterator', 'WebPDemuxDelete',
    },
    'libwebpmux.a': {
        'WebPGetMuxVersion', 'WebPNewInternal', 'WebPMuxSetImage', 'WebPMuxSetChunk', 'WebPMuxAssemble',
        'WebPMuxDelete', 'WebPAnimEncoderNewInternal', 'WebPAnimEncoderAdd', 'WebPAnimEncoderAssemble',
        'WebPAnimEncoderDelete',
    },
    'libsharpyuv.a': {'SharpYuvConvert', 'SharpYuvGetConversionMatrix'},
}


def build_inputs(sdk_build, sdk_profile, with_mux):
    lock, lock_hash = metadata_snapshot(port / 'source_lock.json')
    require(sha_file(port / 'xos_pthread_flags.patch') == lock['patch_sha256'], 'WebP patch differs from source lock')
    for name, digest in lock['notices'].items():
        require(sha_file(port / (name + '.upstream')) == digest, 'WebP upstream notice changed: ' + name)
    profile, profile_hash = metadata_snapshot(sdk_profile)
    binding = verify_profile(profile, 'glibc', sdk_build)
    require({'threads', 'cxx_runtime'} <= set(profile['features']), 'WebP requires the glibc C/C++ thread profile')
    manifest, sdk_hash = metadata_snapshot(sdk_build / 'manifest.json',
                                           profile['sdk_binding']['sdk_manifest_sha256'])
    tools = {}
    for suffix in ('gcc', 'as', 'ld', 'ar', 'ranlib', 'nm', 'g++'):
        name = 'x86_64-elf-' + suffix
        tool = tool_identity(name)
        require(tool['available'] and tool['version_exit_code'] == 0
                and tool['sha256'] == manifest['tools'][name]['sha256'], name + ' differs from the selected SDK')
        tools[suffix] = tool
    inputs = {
        'with_mux': with_mux, 'version': lock['version'], 'source_lock_sha256': lock_hash,
        'archive_sha256': lock['sha256'], 'patch_sha256': lock['patch_sha256'], 'notices': lock['notices'],
        'builder_sha256': sha_file(port / 'build_target.py'), 'verifier_sha256': sha_file(__file__),
        'compiler_wrapper_sha256': sha_file(wrapper), 'binutils_selector_sha256': sha_file(port.parent / 'icu/icu_target.py'),
        'sdk_manifest_sha256': sdk_hash, 'sdk_profile_sha256': profile_hash, 'profile_binding': binding,
        'target_tools': {name: tool['sha256'] for name, tool in tools.items()},
    }
    if with_mux:
        inputs['fixture_sha256'] = sha_file(fixture)
    return inputs, lock, profile, tools


def check_library(path, nm):
    with read_archive(path) as members:
        require(members, 'empty WebP archive: ' + path.name)
        for name in members:
            target_object(members.prefix(name, 64), path.name + ':' + name)
    output = subprocess.check_output([nm, '-g', '--defined-only', '-P', path], text=True)
    defined = {parts[0] for line in output.splitlines() if len(parts := line.split()) >= 3 and parts[1] == 'T'}
    missing = required_symbols[path.name] - defined
    require(not missing, path.name + ' missing functions: ' + ', '.join(sorted(missing)))


def installed_files(prefix, inputs, nm):
    require(prefix.is_dir() and not prefix.is_symlink(), 'invalid WebP installation')
    files = {}
    for path in prefix.rglob('*'):
        require(not path.is_symlink() and (path.is_dir() or path.is_file()), 'invalid WebP entry: ' + str(path))
        if path.is_file():
            files[path.relative_to(prefix).as_posix()] = sha_file(path)
    headers = {key: value for key, value in files.items() if key.startswith('include/')}
    require(sha256(canonical(headers)).hexdigest() == header_digests[inputs['with_mux']],
            'WebP headers differ from locked release')
    for name, digest in inputs['notices'].items():
        require(files.get('share/licenses/libwebp/' + name) == digest, 'WebP installed notice changed: ' + name)
    for library in required_symbols:
        if library == 'libwebpmux.a' and not inputs['with_mux']:
            require('lib/' + library not in files, 'unexpected WebPMux library')
            continue
        check_library(relative_file(prefix, 'lib/' + library), nm)
    return files


def mux_probe(target):
    path = relative_file(target, 'webp_mux.elf')
    headers = verify_elf(path)
    require(any(item['type'] == 1 and item['flags'] & 1 for item in headers), 'WebP probe lacks executable code')
    return {'probe_sha256': sha_file(path), 'guest_qualification': 'not_run'}


def load_mux_target(target, sdk_build, sdk_profile):
    """Return a verified mux build receipt, including the SHA-256 of manifest.json."""
    require(target.is_dir() and not target.is_symlink(), 'invalid WebP target')
    receipt, digest = metadata_snapshot(relative_file(target, 'manifest.json'))
    require(receipt.get('with_mux') is True, 'WebP target needs --with-mux')
    inputs, _, _, tools = build_inputs(sdk_build, sdk_profile, True)
    files = installed_files(target / 'prefix', inputs, tools['nm']['path'])
    expected = {'status': 'static_webp_installed', **inputs, 'files': files, **mux_probe(target)}
    require(canonical(receipt) == canonical(expected), 'WebP target differs from SDK, recipe or installation')
    return {**expected, 'manifest_sha256': digest}


def verify_mux_target(target, sdk_build, sdk_profile, receipt):
    """Recheck all consumed inputs before publishing a consumer's receipt."""
    current = load_mux_target(target, sdk_build, sdk_profile)
    require(canonical(current) == canonical(receipt), 'WebP target changed during the build')
