#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Finish a configured XOS WebCore Ninja graph and record the static link inputs."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
from tempfile import TemporaryDirectory

import link_local_page as link

# Require real compiler dependencies for each of the five inputs, including
# original units included through a generated UnifiedSource translation unit.
witnesses = {
    'libWebCore.a': (
        'WebCore/dom/Document.cpp', 'WebCore/html/parser/HTMLDocumentParser.cpp',
        'WebCore/css/parser/CSSParser.cpp', 'WebCore/page/Page.cpp',
        'WebCore/page/LocalFrameView.cpp', 'WebCore/rendering/RenderView.cpp',
        'WebCore/platform/graphics/skia/GraphicsContextSkia.cpp', 'WebCore/platform/xos/SharedMemoryXOS.cpp'),
    'libPAL.a': ('WebCore/PAL/pal/crypto/openssl/CryptoDigestOpenSSL.cpp',),
    'libWTF.a': ('WTF/wtf/Threading.cpp',),
    'libJavaScriptCore.a': ('JavaScriptCore/runtime/VM.cpp',),
    'libbmalloc.a': ('bmalloc/bmalloc/bmalloc.cpp',),
}
generated_witnesses = ('HTMLNames.cpp', 'JSDocument.cpp')
symbol_prefixes = {
    'WebCore/dom/Document.cpp': 'WebCore::Document::',
    'WebCore/html/parser/HTMLDocumentParser.cpp': 'WebCore::HTMLDocumentParser::',
    'WebCore/css/parser/CSSParser.cpp': 'WebCore::CSSParser::parseValue(',
    'WebCore/page/LocalFrameView.cpp': 'WebCore::LocalFrameView::paintContents(',
    'WebCore/platform/graphics/skia/GraphicsContextSkia.cpp': 'WebCore::GraphicsContextSkia::',
    'WebCore/PAL/pal/crypto/openssl/CryptoDigestOpenSSL.cpp': 'PAL::Crypto::CryptoDigest::',
    'JavaScriptCore/runtime/VM.cpp': 'JSC::VM::',
    'WTF/wtf/Threading.cpp': 'WTF::Thread::',
}
config_probe = '''#if !OS(XOS) || !CPU(X86_64) || !USE(SKIA) || !USE(HARFBUZZ) || USE(SKIA_ENCODERS) != @encoders@
#error Expected the XOS x86-64 CPU Skia and HarfBuzz target
#endif
#if ENABLE(JIT) || ENABLE(WEBASSEMBLY) || ENABLE(WEBGL) || ENABLE(WEBGPU)
#error Unexpected engine feature in the XOS software target
#endif
'''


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


def build_environment(args, cache, temporary, record, inputs):
    binding, tools = link.bind_sdk(args.sdk_kit, record, inputs, record)
    manifest, _ = link.metadata_snapshot(args.sdk_kit / 'sdk/manifest.json', record['sdk_manifest_sha256'])
    for suffix in ('gcc', 'ranlib'):
        name = 'x86_64-elf-' + suffix
        tool = link.tool_identity(name)
        if tool.get('version_exit_code') != 0:
            raise ValueError(f'{name} unavailable')
        tools[suffix] = Path(tool['path'])
        record['target_tools'][name] = inputs.bind(tools[suffix], manifest['tools'][name]['sha256'])
    wrapper = inputs.bind(link.webkit / 'icu/xos-compiler')
    for key, driver in (('CMAKE_C_COMPILER', 'cc'), ('CMAKE_CXX_COMPILER', 'cxx')):
        path = Path(cache[key])
        if path.name != driver or inputs.bind(path) != wrapper:
            raise ValueError(f'{key} differs from the WebKit XOS SDK driver')
    for suffix in ('ar', 'ranlib'):
        inputs.bind(Path(cache['CMAKE_' + suffix.upper()]), record['target_tools']['x86_64-elf-' + suffix])
    record['compiler_wrapper_sha256'] = wrapper
    record['tools'] = {'target_gcc': binding['compiler']['version']}
    for name, key in (('ninja', 'CMAKE_MAKE_PROGRAM'), ('cmake', 'CMAKE_COMMAND')):
        tools[name] = Path(cache[key])
        record['tools'][name + '_sha256'] = inputs.bind(tools[name])
        record['tools'][name] = subprocess.check_output([tools[name], '--version'], text=True).splitlines()[0]
    includes = temporary / 'includes.txt'
    includes.write_text('\n'.join(binding['cxx_runtime']['include_directories']) + '\n')
    for name in ('as', 'ld'):
        (temporary / name).symlink_to(tools[name])
    env, _ = link.clean_build_environment(os.environ)
    env.update(LC_ALL='C', COMPILER_PATH=str(temporary), XOS_ICU_CXX=str(tools['g++']),
               XOS_ICU_CC=str(tools['gcc']), XOS_ICU_CXX_INCLUDES=str(includes),
               XOS_ICU_SDK=str(args.sdk_kit / 'sdk/sysroot'))
    return env, tools


def build_archives(ninja, build, env, output, record, targets, incremental, jobs):
    dry_run = [ninja, '-n', *targets]

    def idle():
        return subprocess.check_output(dry_run, cwd=build, env=env).strip() == b'ninja: no work to do.'

    if not incremental and not idle():
        record['status'] = 'pending_build'
        raise ValueError('Unbuilt WebCore inputs, select --incremental to build pending targets')
    record['ninja_build'] = link.run_logged([ninja, '-j', str(jobs), *targets], env,
                                            output / 'archive_build.log', cwd=build)
    record['archive_build_exit'] = record['ninja_build']['exit']
    if record['archive_build_exit']:
        raise RuntimeError('WebCore failed, see archive_build.log')
    if not idle():
        raise ValueError('WebCore has pending Ninja work after the build')
    record['ninja_dry_run'] = 'no work to do'


def archive_objects(ninja, build, env, name):
    query = subprocess.check_output([ninja, '-t', 'query', 'lib/' + name], cwd=build, env=env, text=True)
    sources = query.partition('  outputs:')[0]
    if not re.search(r'^  input: \S*STATIC_LIBRARY_LINKER', sources, re.M):
        raise ValueError(f'{name} lacks a Ninja static archive rule')
    objects = [line[4:] for line in sources.splitlines()
               if line.startswith('    ') and not line.startswith('    |') and line.endswith(('.o', '.obj'))]
    if not objects or len(set(objects)) != len(objects):
        raise ValueError(f'Expected distinct target objects for {name}')
    return objects


def verify_members(path, ar, objects, inputs):
    """Check the archive bytes against the Ninja object list, even for repeated basenames."""
    info = link.archive_info(path, ar, inputs)
    if info['members'] != len(objects):
        raise ValueError(f'{path.name} member count differs from the Ninja graph')
    expected = sha256()
    for obj in objects:
        expected.update(bytes.fromhex(inputs.bind(obj)))
    if 'thin_members_sha256' in info:
        actual = info['thin_members_sha256']
    else:
        offsets = subprocess.check_output([ar, 'tO', path], text=True).splitlines()
        members = sha256()
        with path.open('rb') as stream:
            for line in offsets:
                address = int(line.rsplit(' ', 1)[1], 16)
                stream.seek(address - 12)
                remaining = int(stream.read(10))
                stream.seek(address)
                digest = sha256()
                while remaining:
                    data = stream.read(min(remaining, 1024 * 1024))
                    if not data:
                        raise ValueError(f'Truncated archive {path.name}')
                    digest.update(data)
                    remaining -= len(data)
                members.update(digest.digest())
        actual = members.hexdigest()
    if actual != expected.hexdigest():
        raise ValueError(f'{path.name} member bytes differ from the Ninja graph')
    info['ninja_objects_sha256'] = actual
    return info


def check_symbol(nm, obj, prefix, env):
    """Check actual definitions in the object, beyond an include in a depfile."""
    command = [nm, '--defined-only', '--extern-only', '--no-sort', '--demangle', obj]
    found = False
    with subprocess.Popen(command, stdout=subprocess.PIPE, env=env) as process:
        for line in process.stdout:
            if line.partition(b' T ')[2].startswith(prefix.encode()):
                found = True
        if process.wait() or not found:
            raise ValueError(f'{obj.name} lacks a definition matching {prefix}')


def compiler_witnesses(ninja, nm, build, source, owners, inputs, env):
    wanted = {(source / 'Source' / unit).resolve(): (name, unit)
              for name, units in witnesses.items() for unit in units}
    suffixes = {path.name for path in wanted} | set(generated_witnesses)
    endings = tuple(os.fsencode(name) + b'\n' for name in suffixes)
    generated = build.resolve()
    paths = {}
    # Parse the dep log as a stream. A WebCore build has millions of repeated header paths.
    with subprocess.Popen([ninja, '-t', 'deps'], cwd=build, env=env, stdout=subprocess.PIPE) as deps:
        owner = None
        for line in deps.stdout:
            if not line.startswith(b' '):
                obj = os.fsdecode(line.partition(b': #deps ')[0])
                owner = owners.get(obj) if line.endswith(b' (VALID)\n') else None
            elif owner and line.endswith(endings):
                path = (build / os.fsdecode(line.strip())).resolve()
                if path in wanted and wanted[path][0] == owner:
                    unit = wanted[path][1]
                elif owner == 'libWebCore.a' and path.name in generated_witnesses and path.is_relative_to(generated):
                    unit = 'generated/' + path.name
                else:
                    continue
                paths[unit] = (owner, path, build / obj)
        if deps.wait():
            raise RuntimeError('Ninja compiler dependencies unavailable')
    required = {unit for _, unit in wanted.values()} | {'generated/' + name for name in generated_witnesses}
    missing = required - paths.keys()
    if missing:
        raise ValueError('Missing compiled source witnesses: ' + ', '.join(sorted(missing)))
    found = {}
    for unit, (owner, path, obj) in paths.items():
        found[unit] = {'archive': owner, 'source_sha256': inputs.bind(path), 'object_sha256': inputs.bind(obj)}
        if unit in symbol_prefixes:
            check_symbol(nm, obj, symbol_prefixes[unit], env)
            found[unit]['defined_symbol_prefix'] = symbol_prefixes[unit]
    return found


def verify_compilers(build, source, commands, owners, cache, temporary, env, inputs, record):
    flags = link.compile_flags(commands, build)
    build, source = build.resolve(), source.resolve()
    expected = {(build / name).resolve() for name in owners
                if name.endswith(('.cpp.o', '.cpp.obj', '.c.o', '.c.obj'))}
    generated = {}
    for item in commands:
        obj = (build / item.get('output', '')).resolve()
        if obj not in expected:
            continue
        expected.remove(obj)
        if 'arguments' in item:
            compiler = item['arguments'][0]
        else:
            lexer = shlex.shlex(item['command'], posix=True)
            lexer.whitespace_split = True
            compiler = lexer.get_token()
        drivers = {cache['CMAKE_CXX_COMPILER']}
        if item['file'].endswith('.c'):
            drivers.add(cache['CMAKE_C_COMPILER'])
        if compiler not in drivers or Path(item['directory']).resolve() != build:
            raise ValueError('Ninja input uses a different compiler or working directory')
        unit = (build / item['file']).resolve()
        if unit.is_relative_to(build):
            generated[str(unit.relative_to(build))] = inputs.bind(unit)
        elif not unit.is_relative_to(source):
            raise ValueError('Unexpected translation unit outside the configured source and build')
    if expected or not generated:
        raise ValueError('Incomplete WebCore translation unit database')
    record['generated_unit_count'] = len(generated)
    record['generated_units_sha256'] = sha256(json.dumps(generated, sort_keys=True).encode()).hexdigest()
    probe = temporary / 'check_config.cpp'
    probe.write_text(config_probe.replace('@encoders@', '1' if cache['USE_SKIA_ENCODERS'] == 'ON' else '0'))
    command = [cache['CMAKE_CXX_COMPILER'], *flags, '-include', source / 'Source/WebCore/config.h', '-E', probe,
               '-o', os.devnull]
    record['config_probe_sha256'] = link.sha(probe)
    log = temporary / 'config_probe.log'
    record['config_probe'] = link.run_logged(command, env, log, cwd=build)
    if record['config_probe']['exit']:
        raise RuntimeError('Effective WebCore configuration failed: ' + log.read_text(errors='replace')[:800])


def bind_configured_libraries(path, inputs, record):
    config, digest = link.metadata_snapshot(path)
    record['configure_receipt_sha256'] = inputs.bind(path, digest)
    inputs.bind(link.page / 'configure_software.py', config['builder_sha256'])
    active = record['configuration']['skia_encoders']
    if (config['status'] != 'software_webcore_configured' or config['configure']['exit'] != 0
            or config.get('skia_encoders', False) is not active
            or set(config['libraries']) != link.target_dependencies(active)
            or config['software_lock_sha256'] != record['software_source_lock_sha256']):
        raise ValueError('Configured libraries differ from the WebCore graph')
    for key in ('sdk_profile_sha256', 'sdk_manifest_sha256', 'prepared_source_manifest_sha256', 'source_archive_sha256'):
        if config[key] != record[key]:
            raise ValueError('Configured WebCore input differs: ' + key)
    for name, key in {**link.graph_files, 'cmakeconfig.h': 'cmake_config_header_sha256'}.items():
        if config['graph'][name] != record[key]:
            raise ValueError('Configured WebCore graph differs: ' + name)
    record['libraries'] = config['libraries']


def record_archive(args, record):
    inputs = link.input_set()
    record['builder_sha256'] = inputs.bind(Path(__file__))
    record['link_recipe_sha256'] = inputs.bind(Path(link.__file__))
    record['prepared_source_manifest_sha256'] = inputs.bind(args.prepared / 'manifest.json')
    manifest = json.loads((args.prepared / 'manifest.json').read_bytes())
    upstream = json.loads((link.webkit / 'source_lock.json').read_bytes())
    if manifest['status'] != 'source_prepared' or manifest['archive_sha256'] != upstream['sha256']:
        raise ValueError('The prepared source does not match the WPE source lock')
    record['source_archive_sha256'] = upstream['sha256']
    record['software_source_lock_sha256'] = inputs.bind(link.page / 'source_lock.json',
                                                       manifest['software_lock_sha256'])
    inputs.bind(link.webkit / 'source_lock.json', manifest['base_lock_sha256'])
    inputs.bind(link.page / 'prepare_source.py', manifest['recipe_sha256'])
    inputs.bind(args.prepared / 'patch.log', manifest['patch_log_sha256'])
    software = json.loads((link.page / 'source_lock.json').read_bytes())
    patches = [{'path': path, 'sha256': checksum} for path, checksum in sorted(upstream['patches'].items())]
    patches.extend(software['patches'])
    if manifest['patches'] != patches or manifest['platform_sources'] != upstream['platform_sources']:
        raise ValueError('Prepared source inputs differ from the software recipe')
    for entry in patches:
        inputs.bind(link.webkit / entry['path'], entry['sha256'])
    source = args.prepared / 'source' / upstream['archive_root']
    for name, digest in upstream['platform_sources'].items():
        inputs.bind(source / 'Source/WTF/wtf/xos' / Path(name).name, digest)
    for units in witnesses.values():
        for unit in units:
            inputs.bind(source / 'Source' / unit)
    cache = read_configuration(args.build, source, args.sdk_kit / 'sdk/sysroot')
    active = cache['USE_SKIA_ENCODERS'] == 'ON'
    record['configuration'] = {'port': cache['PORT'], 'build_type': cache['CMAKE_BUILD_TYPE'], 'skia_encoders': active,
                               'software_webcore': True, 'jit': False, 'wasm': False, 'webgl': False, 'webgpu': False}
    record['sdk_manifest_sha256'] = inputs.bind(args.sdk_kit / 'sdk/manifest.json')
    record['sdk_profile_sha256'] = inputs.bind(args.sdk_kit / 'profile.json')
    for name, field in [('CMakeCache.txt', 'cmake_cache'), ('build.ninja', 'build_ninja'),
                        ('compile_commands.json', 'compile_commands'), ('cmakeconfig.h', 'cmake_config_header')]:
        record[field + '_sha256'] = inputs.bind(args.build / name)
    config_path = args.build / 'xos/configure.json'
    if active or config_path.exists():
        bind_configured_libraries(config_path, inputs, record)
    with TemporaryDirectory(dir=args.output) as temporary:
        env, tools = build_environment(args, cache, Path(temporary), record, inputs)
        ninja = tools['ninja']
        record['status'] = 'archive_build_failed'
        targets = ['WebCore', *('lib/' + name for name in link.engine_names)]
        build_archives(ninja, args.build, env, args.output, record, targets, args.incremental, args.jobs)
        record['status'] = 'verification_failed'
        for name, field in (('.ninja_log', 'ninja_log'), ('.ninja_deps', 'ninja_deps')):
            record[field + '_sha256'] = inputs.bind(args.build / name)
        owners = {}
        record['archives'] = {}
        for name in link.engine_names:
            objects = archive_objects(ninja, args.build, env, name)
            owners.update(dict.fromkeys(objects, name))
            record['archives'][name] = verify_members(args.build / 'lib' / name, tools['ar'],
                                                      [args.build / obj for obj in objects], inputs)
        commands = json.loads((args.build / 'compile_commands.json').read_bytes())
        verify_compilers(args.build, source, commands, owners, cache, Path(temporary), env, inputs, record)
        record['source_witnesses'] = compiler_witnesses(ninja, tools['nm'], args.build, source, owners, inputs, env)
    # Round-trip the exact consumer checks before assigning a successful status.
    candidate = {**record, 'status': 'full_static_archive_passed'}
    link.bind_graph(args, candidate, inputs, {})
    profile, _ = link.metadata_snapshot(args.sdk_kit / 'profile.json', record['sdk_profile_sha256'])
    link.verify_profile(profile, 'glibc', args.sdk_kit / 'sdk')
    inputs.recheck()
    record['status'] = candidate['status']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('prepared', 'build', 'sdk-kit', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    parser.add_argument('--incremental', action='store_true', help='allow Ninja to build pending WebCore work')
    parser.add_argument('--jobs', type=int, default=1)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    if any(args.output.resolve().is_relative_to(path.resolve()) for path in (args.sdk_kit, args.prepared, args.build)):
        parser.error('Use a fresh output directory outside the SDK, prepared source and Ninja graph')
    args.output.mkdir(parents=True, exist_ok=False)
    record = {'status': 'preflight_failed', 'local_page_link': {'status': 'not_run'}, 'local_page_guest': 'not_run'}
    try:
        record_archive(args, record)
    except (ValueError, OSError, KeyError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{record['status']}: {error}\n")
    finally:
        (args.output / 'archive.json').write_text(json.dumps(record, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
