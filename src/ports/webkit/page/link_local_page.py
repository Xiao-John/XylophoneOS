#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile the ClarkE local-page probe or link it against a completed XOS WebCore build."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory

page = Path(__file__).resolve().parent
webkit = page.parent
root = webkit.parents[2]
fixtures = root / 'tests/fixtures/webkit'
default_receipt = root / 'docs/reports/clarke_webcore_full_archive_20261127/archive.json'
sys.path.insert(0, str(root / 'scripts'))
from build_glibc_program import sha, verify_elf
from glibc_g1_probe import clean_build_environment, tool_identity
from xypm_sdk_profile import metadata_snapshot, target_object, verify_profile

engine_names = ('libWebCore.a', 'libPAL.a', 'libJavaScriptCore.a', 'libWTF.a', 'libbmalloc.a')
graph_files = {'compile_commands.json': 'compile_commands_sha256',
               'CMakeCache.txt': 'cmake_cache_sha256', 'build.ninja': 'build_ninja_sha256'}
dependencies = {f'lib{name}.a' for name in (
    'icudata', 'icuuc', 'icui18n', 'skia_raster', 'skia_fontconfig', 'harfbuzz', 'harfbuzz-icu',
    'fontconfig', 'freetype', 'xml2', 'sqlite3', 'z', 'png', 'jpeg', 'webp', 'webpdemux',
    'sharpyuv', 'crypto')}
runtime_names = ('libstdc++.a', 'libsupc++.a', 'libc.a', 'libm.a', 'libxos_terminal.a', 'libgcc.a')
unbound = object()
log_limit = 4 * 1024 * 1024


class input_set:
    """Check the same path-to-content binding again before publishing the ELF."""

    def __init__(self):
        self.files = {}

    def bind(self, path, expected=unbound):
        if path not in self.files:
            self.files[path] = sha(path)
        if expected is not unbound and self.files[path] != expected:
            raise ValueError(f'{path.name} differs from its recorded digest')
        return self.files[path]

    def recheck(self):
        for path, checksum in self.files.items():
            if sha(path) != checksum:
                raise ValueError(f'{path.name} changed during the link')


def target_dependencies(skia_encoders):
    if type(skia_encoders) is not bool:
        raise ValueError('Invalid Skia encoder mode')
    return dependencies | ({'libwebpmux.a'} if skia_encoders else set())


def check_configuration(record):
    if (record['status'] != 'full_static_archive_passed' or record['archive_build_exit'] != 0
            or set(record['archives']) != set(engine_names)
            or not all(isinstance(value, dict) for value in record['archives'].values())):
        raise ValueError('Expected a complete software archive receipt')
    config = record['configuration']
    required = target_dependencies(config.get('skia_encoders', False))
    if config.get('skia_encoders') and set(record.get('libraries', {})) != required:
        raise ValueError('Incomplete encoder dependency receipt')
    if (config['port'] != 'JSCOnly' or config['software_webcore'] is not True
            or any(config[feature] is not False for feature in ('jit', 'wasm', 'webgl', 'webgpu'))):
        raise ValueError('Expected the XOS software WebCore configuration')


def bind_graph_inputs(args, record, inputs, receipt):
    """Bind a prepared tree and compiler database independently of the chosen fixture."""
    software = json.loads((page / 'source_lock.json').read_bytes())
    receipt['software_lock_sha256'] = inputs.bind(page / 'source_lock.json', record['software_source_lock_sha256'])
    receipt['source_lock_sha256'] = inputs.bind(webkit / 'source_lock.json', software['base_lock_sha256'])
    upstream = json.loads((webkit / 'source_lock.json').read_bytes())
    prepared = args.prepared / 'manifest.json'
    receipt['prepared_source_manifest_sha256'] = inputs.bind(prepared, record['prepared_source_manifest_sha256'])
    manifest = json.loads(prepared.read_bytes())
    patches = [{'path': name, 'sha256': value} for name, value in sorted(upstream['patches'].items())]
    patches.extend(software['patches'])
    if (manifest['status'] != 'source_prepared' or manifest['source'] != 'source/' + upstream['archive_root']
            or manifest['archive_sha256'] != upstream['sha256'] or record['source_archive_sha256'] != upstream['sha256']
            or manifest['base_lock_sha256'] != receipt['source_lock_sha256']
            or manifest['software_lock_sha256'] != receipt['software_lock_sha256']
            or manifest['patches'] != patches or manifest['platform_sources'] != upstream['platform_sources']):
        raise ValueError('Prepared WebCore tree does not match the locked software source')
    for patch in patches:
        inputs.bind(webkit / patch['path'], patch['sha256'])
    for name, checksum in upstream['platform_sources'].items():
        inputs.bind(webkit / name, checksum)
    for name in ('software_context', 'software_buffers', 'software_graph'):
        receipt[name + '_sha256'] = inputs.bind(page / (name + '.patch'))
    for name, key in graph_files.items():
        receipt[key] = inputs.bind(args.build / name, record[key])
    receipt['source_archive_sha256'] = manifest['archive_sha256']
    return args.prepared / manifest['source']


def read_configuration(build, source, sdk):
    cache = dict(re.findall(r'^([A-Za-z0-9_]+):[^=\n]+=(.*)$', (build / 'CMakeCache.txt').read_text(), re.M))
    if cache['CMAKE_GENERATOR'] != 'Ninja' or cache['PORT'] != 'JSCOnly':
        raise ValueError('Expected a JSCOnly Ninja graph')
    for key, path in (('CMAKE_HOME_DIRECTORY', source), ('CMAKE_SYSROOT', sdk)):
        if Path(cache[key]).resolve(strict=True) != path.resolve(strict=True):
            raise ValueError(f'{key} differs from the requested input')
    for key in ('ENABLE_STATIC_JSC', 'XOS_WEBCORE_SOFTWARE', 'USE_SKIA'):
        if cache[key].upper() not in ('1', 'ON', 'TRUE', 'YES'):
            raise ValueError(f'{key} is required')
    if cache['USE_SKIA_ENCODERS'] not in ('ON', 'OFF'):
        raise ValueError('Expected an explicit USE_SKIA_ENCODERS setting')
    for key in ('ENABLE_JIT', 'ENABLE_WEBASSEMBLY', 'ENABLE_WEBGL', 'ENABLE_WEBGPU'):
        if cache[key].upper() not in ('0', 'OFF', 'FALSE', 'NO'):
            raise ValueError(f'{key} must be disabled')
    return cache


def configured_graph(args, inputs, receipt):
    """Verify a configured software graph before any archive is available."""
    path = args.build / 'xos/configure.json'
    config, digest = metadata_snapshot(path)
    receipt['configure_receipt_sha256'] = inputs.bind(path, digest)
    if config['status'] != 'software_webcore_configured' or config['configure']['exit'] != 0:
        raise ValueError('Expected a successfully configured software WebCore target')
    receipt['configure_recipe_sha256'] = inputs.bind(page / 'configure_software.py', config['builder_sha256'])
    # Configuration and archive receipts name these same files differently.
    expected = {key: config[key] for key in ('sdk_profile_sha256', 'sdk_manifest_sha256', 'sdk_tree_sha256',
                                            'prepared_source_manifest_sha256', 'source_archive_sha256')}
    expected['software_source_lock_sha256'] = config['software_lock_sha256']
    for name, key in graph_files.items():
        expected[key] = config['graph'][name]
    expected['cmake_config_header_sha256'] = inputs.bind(args.build / 'cmakeconfig.h', config['graph']['cmakeconfig.h'])
    receipt['cmake_config_header_sha256'] = expected['cmake_config_header_sha256']
    source = bind_graph_inputs(args, expected, inputs, receipt)
    cache = read_configuration(args.build, source, args.sdk_kit / 'sdk/sysroot')
    if config.get('skia_encoders', False) is not (cache['USE_SKIA_ENCODERS'] == 'ON'):
        raise ValueError('Skia encoder mode differs from the CMake cache')
    driver = Path(cache['CMAKE_CXX_COMPILER'])
    if driver.name != 'cxx' or inputs.bind(driver) != inputs.bind(webkit / 'icu/xos-compiler'):
        raise ValueError('The configured C++ compiler differs from the WebKit SDK driver')
    return source, expected, config['libraries']


def bind_graph(args, record, inputs, receipt):
    check_configuration(record)
    source = bind_graph_inputs(args, record, inputs, receipt)
    return bind_page_fixture(source, inputs, receipt)


def bind_page_fixture(source, inputs, receipt):
    test_page = source / 'Source/WebCore/testing/TestPage.cpp'
    receipt['test_page_sha256'] = inputs.bind(test_page)
    receipt['fixture_sha256'] = inputs.bind(fixtures / 'local_page.cpp')
    receipt['page_owner_sha256'] = inputs.bind(webkit / 'threading/page_owner.hpp')
    receipt['offline_page_strategy_sha256'] = inputs.bind(webkit / 'page/offline_page_strategy.hpp')
    receipt['html_sha256'] = inputs.bind(fixtures / 'local_page.html')
    return test_page


def bind_sdk(kit, record, inputs, receipt):
    sdk = kit / 'sdk'
    profile, profile_sha = metadata_snapshot(kit / 'profile.json', record['sdk_profile_sha256'])
    inputs.bind(kit / 'profile.json', profile_sha)
    receipt['sdk_profile_sha256'] = profile_sha
    receipt['sdk_manifest_sha256'] = inputs.bind(sdk / 'manifest.json', record['sdk_manifest_sha256'])
    binding = verify_profile(profile, 'glibc', sdk)
    if 'cxx_runtime' not in profile['features']:
        raise ValueError('A matching static XOS glibc C/C++ SDK is required')
    receipt['sdk_tree_sha256'] = binding['sdk_tree_sha256']
    manifest, _ = metadata_snapshot(sdk / 'manifest.json', profile['sdk_binding']['sdk_manifest_sha256'])
    tools = {}
    receipt['target_tools'] = {}
    for suffix in ('g++', 'as', 'ld', 'ar', 'nm'):
        name = 'x86_64-elf-' + suffix
        tool = tool_identity(name)
        if tool.get('version_exit_code') != 0:
            raise ValueError(f'{name} unavailable')
        tools[suffix] = Path(tool['path'])
        if suffix != 'nm' or name in manifest['tools']:
            inputs.bind(tools[suffix], manifest['tools'][name]['sha256'])
        receipt['target_tools'][name] = inputs.bind(tools[suffix])
    return profile['sdk_binding'], tools


def archive_info(path, ar, inputs, expected=None):
    with path.open('rb') as stream:
        magic = stream.read(8)
    if magic not in (b'!<arch>\n', b'!<thin>\n'):
        raise ValueError(f'{path.name} is not a static archive')
    info = {'bytes': path.stat().st_size, 'sha256': inputs.bind(path), 'members': 0}
    thin = magic == b'!<thin>\n'
    contents = sha256()
    # GNU ar reports payload offsets for ordinary archives. Check every occurrence by
    # offset, including repeated basenames, without materializing the symbol table.
    with path.open('rb') as archive, subprocess.Popen(
            [ar, 't' if thin else 'tO', path], stdout=subprocess.PIPE, text=True) as listing:
        for line in listing.stdout:
            name = line.rstrip('\n')
            if thin:
                # The archive digest covers the index only. Bind the objects in archive order.
                member = path.parent / name
                with member.open('rb') as stream:
                    target_object(stream.read(64), member.name)
                contents.update(bytes.fromhex(inputs.bind(member)))
            else:
                name, address = name.rsplit(' ', 1)
                offset = int(address, 16)
                archive.seek(offset - 60)
                header = archive.read(60)
                size = int(header[48:58])
                if header[58:] != b'`\n' or size < 64 or offset + size > info['bytes']:
                    raise ValueError(f'Invalid member extent in {path.name}')
                target_object(archive.read(64), name)
            info['members'] += 1
        if listing.wait():
            raise RuntimeError(f'Failed to inspect archive {path.name}')
    if thin:
        info['thin_members_sha256'] = contents.hexdigest()
    if not info['members']:
        raise ValueError(f'Empty archive {path.name}')
    if expected is not None:
        for key in ('bytes', 'members', 'sha256', 'thin_members_sha256'):
            if key == 'thin_members_sha256' and key not in expected:
                continue
            if info.get(key) != expected[key]:
                raise ValueError(f'{path.name} differs from archive receipt ({key})')
    return info


def compile_flags(commands, build):
    """Use the actual WebCore target's flags, keeping outputs away from the Ninja tree."""
    for unit in commands:
        output = Path(unit.get('output', ''))
        if ('/CMakeFiles/WebCore.dir/' not in '/' + str(output)
                or not unit['file'].endswith('.cpp')):
            continue
        if Path(unit['directory']).resolve() != build.resolve():
            raise ValueError('Restore the recorded build directory before reusing its commands')
        argv = unit['arguments'] if 'arguments' in unit else shlex.split(unit['command'])
        flags = []
        values = iter(argv[1:])
        for option in values:
            if option in ('-o', '-MF', '-MT', '-MQ'):
                value = next(values, None)
                if value is None or (option == '-o' and (build / value).resolve() != (build / output).resolve()):
                    raise ValueError('Unexpected WebCore compiler output path')
            elif option not in ('-c', '-MD', '-MMD', '-MP', unit['file']):
                if option.startswith(('@', '-MF', '-MT', '-MQ', '-o')):
                    raise ValueError('Expected explicit CMake compilation flags')
                flags.append(option)
        if not {'-c', '-o', unit['file']} <= set(argv):
            raise ValueError('Expected a single WebCore compilation command')
        return flags
    raise ValueError('Missing C++ WebCore target in compile_commands.json')


def compile_page(build, sdk, binding, tools, test_page, temporary, output, inputs, receipt, env,
                 *, program='local_page'):
    from compile_webcore import compile_units

    sources = [fixtures / (program + '.cpp')]
    flags = []
    if test_page is not None:
        sources.append(test_page)
        flags = ['-I', test_page.parent]
    return compile_units(build, sdk, binding, tools, sources, temporary, output, inputs, receipt, env, flags)


def run_logged(command, env, log, *, cwd=None, symbols=None):
    """Keep a bounded private log while inspecting and hashing every diagnostic."""
    digest = sha256()
    size = 0
    with log.open('wb') as stream, subprocess.Popen(
            command, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as process:
        for line in process.stdout:
            if size < log_limit:
                stream.write(line[:log_limit - size])
            digest.update(line)
            size += len(line)
            if symbols is not None and (match := re.search(rb"undefined reference to [`'](.+?)'", line)):
                symbols.add(match[1].decode(errors='replace'))
        status = process.wait()
    return {'exit': status, 'log_sha256': sha(log), 'log_truncated': size > log_limit,
            'diagnostic_sha256': digest.hexdigest(), 'diagnostic_bytes': size,
            'command_sha256': sha256(b'\0'.join(os.fsencode(item) for item in command)).hexdigest()}


def link_command(ld, script, before, archives, after, output):
    # Preserve the XOS CRT hooks (0014_xos_static_crt_link.patch). Keep every library in
    # one group so cyclic dependencies, including those on the C++ runtime, can resolve.
    return [ld, '-static', '--build-id=none', '-z', 'noexecstack', '-z', 'max-page-size=4096',
            '--no-keep-memory', '--reduce-memory-overheads', '--no-demangle', '--warn-once',
            '-T', script, '-o', output, *before, '--start-group', *archives, '--end-group', *after]


def symbol_owners(nm, files, names, env):
    """Match raw ld names to external references and definitions in all supplied inputs."""
    owners = {name: {'references': set(), 'definitions': set()} for name in names}
    if names:
        command = [nm, '--extern-only', '--no-sort', '--no-demangle', '--format=posix', *files]
        label = files[0].name
        occurrences = {}
        with subprocess.Popen(command, stdout=subprocess.PIPE, text=True, env=env) as process:
            for line in process.stdout:
                if line.endswith(':\n'):
                    archive, _, member = line[:-2].partition('[')
                    label = Path(archive).name
                    if member:
                        label += '(' + Path(member.removesuffix(']')).name + ')'
                    count = occurrences[label] = occurrences.get(label, 0) + 1
                    if count > 1:
                        label += f'#{count}'
                    continue
                fields = line.split(None, 2)
                if len(fields) < 2 or fields[0] not in owners:
                    continue
                kind = 'references' if fields[1] in ('U', 'w', 'v') else 'definitions'
                owners[fields[0]][kind].add(label)
            if process.wait():
                raise RuntimeError('Failed to inspect the static link inputs')
    return {name: {kind: sorted(labels) for kind, labels in entries.items()} for name, entries in owners.items()}


def run_link(command, nm, files, log, receipt, env):
    symbols = set()
    info = run_logged(command, env, log, symbols=symbols)
    receipt.update({'link_' + name: value for name, value in info.items()})
    receipt['link_order'] = [path.name for path in files]
    if info['exit']:
        receipt['observed_unresolved_symbols'] = len(symbols)
        receipt['unresolved'] = symbol_owners(nm, files, symbols, env)
        raise RuntimeError(f"GNU ld exited with {info['exit']}, see {log}")


def link_inputs(args, record, inputs, receipt, binding, tools, libraries, expected):
    sdk = args.sdk_kit / 'sdk/sysroot'
    lib = sdk / 'usr/lib'
    archives = [args.build / 'lib' / name for name in engine_names] + libraries
    names = {path.name for path in archives}
    active = record.get('configuration', {}).get('skia_encoders', False)
    required = target_dependencies(active)
    missing = required - names
    if missing:
        raise ValueError('Missing target dependencies: ' + ', '.join(sorted(missing)))
    if len(names) != len(archives) or names.intersection(runtime_names):
        raise ValueError('Duplicate or SDK-owned link archive')
    if names != required | set(engine_names):
        raise ValueError('Unexpected link archive for the configured Skia mode')
    if 'libraries' in record:
        if expected is not None and expected != record['libraries']:
            raise ValueError('Link libraries differ from the configured archive inputs')
        expected = record['libraries']
    expected = {**(expected or {}), **record['archives']}
    receipt['archives'] = {path.name: archive_info(path, tools['ar'], inputs, expected.get(path.name))
                           for path in archives}
    if getattr(args, 'platform_target', None) is not None:
        from build_platform import verify_platform
        platform, receipt['offline_platform'] = verify_platform(args.platform_target, record, inputs)
        archives.insert(len(engine_names), platform)
    runtime = [lib / name for name in runtime_names if 'usr/lib/' + name in binding['link_artifacts']]
    startup = [lib / name for name in ('xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o')]
    finish = [lib / name for name in ('crtend.o', 'crtn.o')]
    script = sdk / 'user.ld'
    receipt['sdk_link_artifacts'] = {str(path.relative_to(sdk)): inputs.bind(
        path, binding['link_artifacts'][str(path.relative_to(sdk))]) for path in [script, *startup, *runtime, *finish]}
    return script, startup, archives + runtime, finish


def build_probe(args, record, inputs, receipt, program, test_page, libraries, *, expected=None, compile_only=False):
    binding, tools = bind_sdk(args.sdk_kit, record, inputs, receipt)
    if 'sdk_tree_sha256' in record and record['sdk_tree_sha256'] != receipt['sdk_tree_sha256']:
        raise ValueError('Configured SDK tree differs from the selected kit')
    if not compile_only:
        script, startup, group, finish = link_inputs(args, record, inputs, receipt, binding, tools, libraries, expected)
    env, _ = clean_build_environment(os.environ)
    env['LC_ALL'] = 'C'
    with TemporaryDirectory(dir=args.output) as name:
        temporary = Path(name)
        receipt['status'] = 'compile_failed'
        objects = compile_page(args.build, args.sdk_kit / 'sdk/sysroot', binding, tools, test_page, temporary,
                               args.output, inputs, receipt, env, program=program)
        if compile_only:
            receipt['status'] = 'verification_failed'
            inputs.recheck()
            receipt['status'] = 'compiled_only'
            return
        receipt['status'] = 'link_failed'
        linked = temporary / (program + '.elf')
        before = startup + objects
        command = link_command(tools['ld'], script, before, group, finish, linked)
        try:
            run_link(command, tools['nm'], before + group + finish, args.output / 'link.log', receipt, env)
        finally:
            try:
                inputs.recheck()
            except (OSError, ValueError):
                receipt['status'] = 'verification_failed'
                raise
        receipt['status'] = 'verification_failed'
        receipt['program_headers'] = verify_elf(linked)
        receipt['elf_sha256'] = sha(linked)
        linked.rename(args.output / linked.name)
        receipt['status'] = 'linked' if program == 'local_page' else 'component_linked'


def archive_inputs(args, expected, libraries, inputs, receipt):
    record, digest = metadata_snapshot(args.archive_receipt)
    receipt['archive_receipt_sha256'] = inputs.bind(args.archive_receipt, digest)
    check_configuration(record)
    for key, value in expected.items():
        if record[key] != value:
            raise ValueError('Archive and configuration receipts differ in ' + key)
    if getattr(args, 'platform_target', None):
        receipt['archive_reader_sha256'] = inputs.bind(page / 'record_archive.py', record['builder_sha256'])
        if (record['link_recipe_sha256'] != inputs.bind(Path(__file__))
                or record['libraries'] != libraries):
            raise ValueError('Archive and configured software link recipes differ')
    path = args.build / 'xos/dependencies.txt'
    receipt['dependencies_sha256'] = inputs.bind(path)
    paths = [Path(line) for line in path.read_text().splitlines()]
    required = target_dependencies(record['configuration'].get('skia_encoders', False))
    if (set(libraries) != required or len(paths) != len(required)
            or {item.name for item in paths} != required or any(not item.is_absolute() for item in paths)):
        raise ValueError('Expected the exact configured target libraries')
    if ('configure_receipt_sha256' in record
            and record['configure_receipt_sha256'] != receipt['configure_receipt_sha256']):
        raise ValueError('Archive and configuration receipts differ in configuration identity')
    for item in paths:
        inputs.bind(item, libraries[item.name]['sha256'])
    return record, paths


def build_page(args, receipt):
    inputs = input_set()
    receipt['builder_sha256'] = inputs.bind(Path(__file__))
    if args.compile_only or getattr(args, 'platform_target', None):
        source, expected, libraries = configured_graph(args, inputs, receipt)
        test_page = bind_page_fixture(source, inputs, receipt)
        if args.compile_only:
            build_probe(args, expected, inputs, receipt, 'local_page', test_page, [], compile_only=True)
            return
        record, paths = archive_inputs(args, expected, libraries, inputs, receipt)
        if args.archive and args.archive != paths:
            raise ValueError('Expected the exact configured dependency list')
        build_probe(args, record, inputs, receipt, 'local_page', test_page, paths, expected=libraries)
        return
    record, digest = metadata_snapshot(args.archive_receipt)
    receipt['archive_receipt_sha256'] = inputs.bind(args.archive_receipt, digest)
    test_page = bind_graph(args, record, inputs, receipt)
    build_probe(args, record, inputs, receipt, 'local_page', test_page, args.archive)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ('sdk-kit', 'prepared', 'build', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    parser.add_argument('--archive', type=lambda value: Path(value).absolute(), action='append', default=[],
                        help='additional target dependency archive (repeat for each library)')
    parser.add_argument('--platform-target', type=lambda value: Path(value).absolute(),
                        help='verified offline backend from build_platform.py')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--archive-receipt', type=Path, default=default_receipt)
    mode.add_argument('--compile-only', action='store_true',
                      help='compile local_page.cpp and upstream TestPage.cpp before building the engine archives')
    args = parser.parse_args()
    if args.compile_only and (args.archive or args.platform_target):
        parser.error('--compile-only does not take link archives')
    if any(args.output.resolve().is_relative_to(path.resolve())
           for path in (args.sdk_kit, args.prepared, args.build, args.platform_target) if path is not None):
        parser.error('Choose a fresh output directory outside the SDK, source and WebCore build')
    args.output.mkdir(parents=True, exist_ok=False)
    stage = 'compile' if args.compile_only else 'link'
    receipt = {'status': 'preflight_failed', 'guest': 'not_run', 'compile_only': args.compile_only}
    try:
        build_page(args, receipt)
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{receipt['status']}: {error}\n")
    finally:
        (args.output / f'local_page_{stage}.json').write_text(json.dumps(receipt, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
