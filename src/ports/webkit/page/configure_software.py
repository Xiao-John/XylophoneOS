#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Configure a static XOS software WebCore Ninja graph against local target builds."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

import link_local_page as link
import record_archive

sys.path.insert(0, str(link.webkit))
from raster.encoder_inputs import encoder_inputs, with_encoders
sys.path.insert(0, str(link.webkit / 'icu'))
from icu_target import load_icu_target, verify_icu_target
from glibc_g1_probe import BUILD_ENV_BLOCKLIST

arguments = ('prepared', 'sdk-kit', 'build', 'icu-target', 'xml-target', 'font-target',
             'fontconfig-target', 'webp-target', 'raster-target', 'font-backend',
             'openssl-prefix', 'sqlite-prefix', 'native-include')
enabled = ('XOS_WEBCORE_SOFTWARE', 'ENABLE_STATIC_JSC', 'USE_SYSTEM_MALLOC', 'USE_SKIA',
           'USE_SYSTEM_UNIFDEF', 'ENABLE_UNIFIED_BUILDS', 'CMAKE_DISABLE_PRECOMPILE_HEADERS',
           'CMAKE_EXPORT_COMPILE_COMMANDS')
disabled = ('ENABLE_JIT', 'ENABLE_DFG_JIT', 'ENABLE_FTL_JIT', 'ENABLE_C_LOOP', 'ENABLE_WEBASSEMBLY',
            'ENABLE_WEBASSEMBLY_BBQJIT', 'ENABLE_WEBASSEMBLY_OMGJIT', 'ENABLE_WEBGL', 'ENABLE_WEBGPU',
            'ENABLE_SAMPLING_PROFILER', 'ENABLE_VIDEO', 'ENABLE_WEB_AUDIO', 'ENABLE_MEDIA_STREAM',
            'ENABLE_WEB_RTC', 'ENABLE_XSLT', 'USE_LCMS', 'USE_WOFF2',
            'USE_AVIF', 'USE_JPEGXL', 'USE_LIBBACKTRACE')
release_flags = ('-g0 -DNDEBUG -Wno-sfinae-incomplete '
                 '--param=ggc-min-expand=10 --param=ggc-min-heapsize=8192')
blocked = BUILD_ENV_BLOCKLIST | {'CMAKE_PREFIX_PATH', 'CMAKE_TOOLCHAIN_FILE', 'CMAKE_GENERATOR',
                                'CMAKE_INCLUDE_PATH', 'CMAKE_LIBRARY_PATH', 'PKG_CONFIG',
                                'PKG_CONFIG_SYSROOT_DIR', 'PKG_CONFIG_DIR'}


def prepared_source(prepared, inputs, record):
    manifest, digest = link.metadata_snapshot(prepared / 'manifest.json')
    record['prepared_source_manifest_sha256'] = inputs.bind(prepared / 'manifest.json', digest)
    software = link.page / 'source_lock.json'
    graph, _ = link.metadata_snapshot(software, manifest['software_lock_sha256'])
    record['software_lock_sha256'] = inputs.bind(software, manifest['software_lock_sha256'])
    base = link.webkit / 'source_lock.json'
    upstream, _ = link.metadata_snapshot(base, graph['base_lock_sha256'])
    inputs.bind(base, manifest['base_lock_sha256'])
    inputs.bind(link.page / 'prepare_source.py', manifest['recipe_sha256'])
    inputs.bind(prepared / 'patch.log', manifest['patch_log_sha256'])
    patches = [{'path': name, 'sha256': value} for name, value in sorted(upstream['patches'].items())]
    patches.extend(graph['patches'])
    if (manifest['status'] != 'source_prepared' or manifest['archive_sha256'] != upstream['sha256']
            or manifest['source'] != 'source/' + upstream['archive_root']
            or manifest['patches'] != patches or manifest['platform_sources'] != upstream['platform_sources']):
        raise ValueError('Prepared WebKit source differs from the software graph')
    for item in patches:
        inputs.bind(link.webkit / item['path'], item['sha256'])
    source = prepared / manifest['source']
    for name, value in upstream['platform_sources'].items():
        inputs.bind(source / 'Source/WTF/wtf/xos' / Path(name).name, value)
    for name in ('CMakeLists.txt', 'Source/cmake/OptionsJSCOnly.cmake', 'Source/ThirdParty/unifdef/unifdef.c',
                 'Source/ThirdParty/skia/include/core/SkCanvas.h', 'Source/ThirdParty/skia/modules/svg/include/SkSVGDOM.h'):
        inputs.bind(source / name)
    record['source_archive_sha256'] = upstream['sha256']
    return source


def target_receipts(args, icu, inputs, record):
    hashes = record['target_manifests'] = {'icu': icu['manifest_sha256']}
    sdk = icu['sdk_manifest_sha256']
    libc = inputs.bind(args.sdk_kit / 'sdk/sysroot/usr/lib/libc.a')
    common = {'profile_binding': icu['profile_binding'], 'icu_target': icu}

    def check(name, directory, status, **expected):
        manifest = directory / ('report.json' if name == 'openssl' else 'manifest.json')
        receipt, digest = link.metadata_snapshot(manifest)
        hashes[name] = inputs.bind(manifest, digest)
        if name != 'font_backend':
            expected['sdk_manifest_sha256'] = sdk
        for key, value in {'status': status, **expected}.items():
            if receipt.get(key) != value:
                raise ValueError(f'{name} target differs in {key}')
        if name == 'raster' and receipt['source_archives']['webkit'] != record['source_archive_sha256']:
            raise ValueError('Skia and WebCore must use the same WPE source')
        if name == 'raster':
            active = record['skia_encoders'] = with_encoders(receipt)
            mux = encoder_inputs(directory, receipt, args.webp_target if active else None,
                                 args.sdk_kit / 'sdk', args.sdk_kit / 'profile.json' if active else None)
            if mux and mux['manifest_sha256'] != hashes['webp']:
                raise ValueError('WebPMux changed during configuration')
        if name == 'font_backend':
            if receipt.get('webp_target_manifest_sha256') != (hashes['webp'] if record['skia_encoders'] else None):
                raise ValueError('Font backend differs from the Skia encoder selection')
        if name == 'webp':
            return {'prefix/' + path: value for path, value in receipt['files'].items()}
        if name == 'openssl':
            return {'prefix/' + path: value for path, value in receipt['installed'].items()}
        return receipt['artifacts']

    fonts = check('font', args.font_target, 'target_font_stack_linked', **common)
    xml = check('xml', args.xml_target, 'target_libxml2_linked', **common)
    config = check('fontconfig', args.fontconfig_target, 'target_fontconfig_linked',
                   sdk_libc_sha256=libc, font_target_manifest_sha256=hashes['font'],
                   xml_target_manifest_sha256=hashes['xml'])
    webp = check('webp', args.webp_target, 'static_webp_installed', sdk_profile_sha256=icu['sdk_profile_sha256'])
    raster = check('raster', args.raster_target, 'target_skia_raster_linked', **common,
                   freetype_target_manifest_sha256=hashes['font'])
    backend = check('font_backend', args.font_backend, 'target_skia_fontconfig_linked',
                    c_sdk_manifest_sha256=sdk, raster_cxx_sdk_manifest_sha256=sdk, libc_sha256=libc,
                    **{name + '_target_manifest_sha256': hashes[name]
                       for name in ('font', 'xml', 'fontconfig', 'raster')})
    sqlite = check('sqlite', args.sqlite_prefix.parent, 'target_sqlite_linked',
                   sdk_profile_sha256=icu['sdk_profile_sha256'], profile_binding=icu['profile_binding'])
    openssl = check('openssl', args.openssl_prefix.parents[1], 'static_sdk_and_probe_linked',
                    sdk_profile_sha256=icu['sdk_profile_sha256'])
    return {args.font_target: fonts, args.xml_target: xml, args.fontconfig_target: config,
            args.sqlite_prefix.parent: sqlite, args.openssl_prefix.parents[1]: openssl,
            args.webp_target: webp, args.raster_target: raster, args.font_backend: backend,
            args.icu_target / 'install': icu['artifacts']}


def dependency_paths(args, source, receipts, inputs, record, ar):
    icu = args.icu_target / 'install'
    xml, fonts, config, webp = (target / 'prefix' for target in
                                (args.xml_target, args.font_target, args.fontconfig_target, args.webp_target))
    raster = args.raster_target
    zlib, png, jpeg = raster / 'zlib', raster / 'codecs/png', raster / 'codecs/jpeg'
    ssl, sqlite = args.openssl_prefix, args.sqlite_prefix
    libraries = {
        'ICU_DATA_LIBRARY_RELEASE': icu / 'lib/libicudata.a',
        'ICU_UC_LIBRARY_RELEASE': icu / 'lib/libicuuc.a',
        'ICU_I18N_LIBRARY_RELEASE': icu / 'lib/libicui18n.a',
        'LIBXML2_LIBRARY': xml / 'lib/libxml2.a', 'SQLite3_LIBRARY': sqlite / 'lib/libsqlite3.a',
        'FREETYPE_LIBRARY': fonts / 'lib/libfreetype.a', 'Fontconfig_LIBRARY': config / 'lib/libfontconfig.a',
        'HarfBuzz_LIBRARY': fonts / 'lib/libharfbuzz.a', 'HarfBuzz_ICU_LIBRARY': fonts / 'lib/libharfbuzz-icu.a',
        'WebP_LIBRARY': webp / 'lib/libwebp.a', 'WebP_DEMUX_LIBRARY': webp / 'lib/libwebpdemux.a',
        'XOS_WEBP_SHARPYUV_LIBRARY': webp / 'lib/libsharpyuv.a', 'OPENSSL_CRYPTO_LIBRARY': ssl / 'lib/libcrypto.a',
        'ZLIB_LIBRARY': zlib / 'lib/libz.a', 'PNG_LIBRARY': png / 'lib/libpng.a', 'JPEG_LIBRARY': jpeg / 'lib/libjpeg.a',
        'XOS_SKIA_RASTER_ARCHIVE': raster / 'cmake/libskia_raster.a',
        'XOS_SKIA_FONTCONFIG_ARCHIVE': args.font_backend / 'libskia_fontconfig.a',
    }
    if record['skia_encoders']:
        libraries['WebP_MUX_LIBRARY'] = webp / 'lib/libwebpmux.a'
        inputs.bind(webp / 'include/webp/mux.h')
    if {path.name for path in libraries.values()} != link.target_dependencies(record['skia_encoders']):
        raise ValueError('Static dependency list differs from the page linker')
    # Use the declared installation layout. Ignore unrelated probes in these receipts.
    expected = {directory / name: value for directory, artifacts in receipts.items()
                for name, value in artifacts.items() if name.endswith('.a')}
    for path in libraries.values():
        if path not in expected:
            raise ValueError(f'Missing library producer: {path.name}')
        inputs.bind(path, expected[path])
    for directory, artifacts in receipts.items():
        if directory in (icu, raster, args.font_backend):
            continue
        subtree = 'prefix/usr/include/' if directory == ssl.parents[1] else 'prefix/include/'
        tree = directory / subtree
        files = {path.relative_to(directory).as_posix(): inputs.bind(path)
                 for path in tree.rglob('*') if path.is_file()}
        if not files or files != {key: value for key, value in artifacts.items() if key.startswith(subtree)}:
            raise ValueError(f'Installed headers differ from {directory.name} receipt')
    record['libraries'] = {path.name: link.archive_info(path, ar, inputs) for path in libraries.values()}
    headers = {
        'ICU_INCLUDE_DIR': (icu / 'include', 'unicode/uvernum.h'),
        'LIBXML2_INCLUDE_DIR': (xml / 'include/libxml2', 'libxml/parser.h'),
        'SQLite3_INCLUDE_DIR': (sqlite / 'include', 'sqlite3.h'),
        'FREETYPE_INCLUDE_DIR_ft2build': (fonts / 'include/freetype2', 'ft2build.h'),
        'FREETYPE_INCLUDE_DIR_freetype2': (fonts / 'include/freetype2', 'freetype/freetype.h'),
        'HarfBuzz_INCLUDE_DIR': (fonts / 'include/harfbuzz', 'hb.h'),
        'HarfBuzz_ICU_INCLUDE_DIR': (fonts / 'include/harfbuzz', 'hb-icu.h'),
        'Fontconfig_INCLUDE_DIR': (config / 'include', 'fontconfig/fontconfig.h'),
        'WebP_INCLUDE_DIR': (webp / 'include', 'webp/decode.h'),
        'ZLIB_INCLUDE_DIR': (zlib / 'include', 'zlib.h'), 'PNG_PNG_INCLUDE_DIR': (png / 'include', 'png.h'),
        'JPEG_INCLUDE_DIR': (jpeg / 'include', 'jpeglib.h'), 'OPENSSL_INCLUDE_DIR': (ssl / 'include', 'openssl/crypto.h'),
    }
    record['headers'] = {key: inputs.bind(directory / name) for key, (directory, name) in headers.items()}
    # Raster exports the library digests but does not list its codec headers.
    record['codec_headers'] = {name: inputs.bind(raster / name) for name in (
        'zlib/include/zconf.h', 'codecs/png/include/pngconf.h', 'codecs/png/include/pnglibconf.h',
        'codecs/jpeg/include/jconfig.h', 'codecs/jpeg/include/jerror.h', 'codecs/jpeg/include/jmorecfg.h')}
    inputs.bind(webp / 'include/webp/demux.h')
    for name in ('openssl/opensslv.h', 'openssl/evp.h'):
        inputs.bind(ssl / 'include' / name)
    native = args.native_include / 'xos'
    # The native process and thread ABI headers include C capacity definitions.
    for name in ('sdk.hpp', 'thread_abi.hpp', 'thread_core.hpp', 'process_abi.hpp', 'vm_abi.hpp',
                 'ipc_v1.hpp', 'net_transport.hpp', 'pipe_capacity.h', 'resource_capacity.h',
                 'resource_limits.h', 'resource_profile.h'):
        inputs.bind(native / name)
    record['native_headers'] = {p.name: inputs.bind(p) for p in sorted(native.iterdir())
                                if p.suffix in ('.h', '.hpp')}
    prefixes = [icu, xml, fonts, config, webp, zlib, png, jpeg, ssl, sqlite]
    paths = {**libraries, **{key: pair[0] for key, pair in headers.items()}, 'OPENSSL_ROOT_DIR': ssl,
             'XOS_SKIA_INCLUDE_DIRECTORY': source / 'Source/ThirdParty/skia',
             'XOS_NATIVE_ABI_INCLUDE': args.native_include}
    return paths, prefixes, sorted(libraries.values(), key=lambda path: path.name)


def write_changed(path, text):
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def bind_driver(path, executable):
    if not path.is_symlink():
        path.symlink_to(executable)
    if path.resolve(strict=True) != executable.resolve(strict=True):
        raise ValueError(f'Unexpected existing driver: {path}')


def compiler_environment(sdk, drivers, tools, include_dirs):
    for name in ('cc', 'cxx'):
        bind_driver(drivers / name, link.webkit / 'icu/xos-compiler')
    binutils = drivers / 'binutils'
    binutils.mkdir(exist_ok=True)
    for name in ('as', 'ld'):
        bind_driver(binutils / name, tools[name])
    includes = drivers / 'includes.txt'
    write_changed(includes, '\n'.join(include_dirs) + '\n')
    # CMake's FindHarfBuzz and FindWebP call pkg_check_modules even with all
    # libraries supplied explicitly. Keep pkg-config away from the host.
    empty = drivers / 'pkgconfig'
    empty.mkdir(exist_ok=True)
    if any(empty.iterdir()):
        raise ValueError('Expected an empty pkg-config search directory')
    values = {'LC_ALL': 'C', 'XOS_ICU_SDK': str(sdk), 'XOS_ICU_CXX_INCLUDES': str(includes),
              'XOS_ICU_CC': str(tools['gcc']), 'XOS_ICU_CXX': str(tools['g++']),
              'COMPILER_PATH': str(binutils), 'PKG_CONFIG_LIBDIR': str(empty)}
    env = {name: value for name, value in os.environ.items() if name not in blocked}
    env.update(values)
    env['PATH'] = str(binutils) + os.pathsep + env['PATH']
    lines = ['unset ' + ' '.join(sorted(blocked))]
    lines.extend(f'export {name}={shlex.quote(value)}' for name, value in values.items())
    lines.append('export PATH=' + shlex.quote(str(binutils)) + ':"$PATH"')
    return env, '\n'.join(lines) + '\n'


def host_unifdef(source, drivers, record):
    path = drivers / 'unifdef'
    env = {name: value for name, value in os.environ.items() if name not in blocked}
    # A caller can reconfigure from a shell that already sourced environment.sh.
    env['PATH'] = os.pathsep.join(p for p in env['PATH'].split(os.pathsep) if p != str(drivers / 'binutils'))
    cc = shutil.which('cc', path=env['PATH'])
    if not cc:
        raise ValueError('A native cc is required for unifdef')
    with TemporaryDirectory(dir=drivers) as temporary:
        binary = Path(temporary) / 'unifdef'
        command = [cc, '-std=gnu99', '-O2', source / 'Source/ThirdParty/unifdef/unifdef.c', '-o', binary]
        record['host_unifdef'] = link.run_logged(command, env, drivers / 'unifdef.log')
        if record['host_unifdef']['exit']:
            raise RuntimeError('Host unifdef compilation failed, see ' + str(drivers / 'unifdef.log'))
        if not path.exists() or link.sha(path) != link.sha(binary):
            binary.replace(path)


def cmake_options(args, tools, paths, prefixes):
    sdk = args.sdk_kit / 'sdk/sysroot'
    drivers = args.build / 'xos'
    optimization = '-Os' if args.optimize_size else '-O0 -DRELEASE_WITHOUT_OPTIMIZATIONS'
    return {
        'PORT': 'JSCOnly', 'CMAKE_SYSTEM_NAME': 'XOS', 'CMAKE_SYSTEM_PROCESSOR': 'x86_64',
        'CMAKE_BUILD_TYPE': 'Release', 'CMAKE_CXX_FLAGS_RELEASE': optimization + ' ' + release_flags,
        'CMAKE_TRY_COMPILE_TARGET_TYPE': 'STATIC_LIBRARY', 'CMAKE_SYSROOT': sdk,
        'CMAKE_C_COMPILER': drivers / 'cc', 'CMAKE_CXX_COMPILER': drivers / 'cxx',
        'CMAKE_AR': tools['ar'], 'CMAKE_RANLIB': tools['ranlib'], 'CMAKE_LINKER': tools['ld'],
        'CMAKE_MAKE_PROGRAM': tools['ninja'], 'UNIFDEF_EXECUTABLE': drivers / 'unifdef',
        'CMAKE_FIND_ROOT_PATH_MODE_PROGRAM': 'NEVER', 'CMAKE_FIND_ROOT_PATH_MODE_LIBRARY': 'ONLY',
        'CMAKE_FIND_ROOT_PATH_MODE_INCLUDE': 'ONLY', 'CMAKE_FIND_ROOT_PATH_MODE_PACKAGE': 'ONLY',
        'CMAKE_FIND_ROOT_PATH': ';'.join(map(str, [sdk, *prefixes])),
        'CMAKE_PREFIX_PATH': ';'.join(map(str, prefixes)), 'PKG_CONFIG_USE_CMAKE_PREFIX_PATH': 'FALSE',
        'WEBKIT_MAX_BUNDLE_SIZE': '2', 'USE_THIN_ARCHIVES': 'ON' if args.thin else 'OFF',
        'USE_SKIA_ENCODERS': 'ON' if 'WebP_MUX_LIBRARY' in paths else 'OFF',
        **dict.fromkeys(enabled, 'ON'), **dict.fromkeys(disabled, 'OFF'), **paths,
    }


def configure_graph(args, source, tools, env, options, record):
    build = args.build
    log = build / 'xos/configure.log'
    command = [tools['cmake'], '-S', source, '-B', build, '-G', 'Ninja']
    command.extend(f'-D{name}={value}' for name, value in options.items())
    record['status'] = 'configure_failed'
    record['configure'] = link.run_logged(command, env, log)
    if record['configure']['exit']:
        raise RuntimeError(f'CMake failed, see {log}')
    record['status'] = 'graph_verification_failed'
    cache = record_archive.read_configuration(build, source, args.sdk_kit / 'sdk/sysroot')
    for name, value in options.items():
        if isinstance(value, Path):
            if Path(cache[name]).resolve(strict=True) != value.resolve(strict=True):
                raise ValueError(f'CMake selected a different {name}')
        elif name in enabled + disabled + ('USE_THIN_ARCHIVES', 'USE_SKIA_ENCODERS', 'CMAKE_CXX_FLAGS_RELEASE') and cache[name] != value:
            raise ValueError(f'CMake did not retain {name}={value}')
    # WebKit may disable a cache option while resolving feature dependencies.
    # Check the generated configuration that is consumed by the build, too.
    definitions = set((build / 'cmakeconfig.h').read_text().splitlines())
    for name in enabled + disabled + ('USE_SKIA_ENCODERS',):
        if name.startswith(('ENABLE_', 'USE_')) and f"#define {name} {int(options[name] == 'ON')}" not in definitions:
            raise ValueError(f'Unexpected generated WebKit setting: {name}')
    commands = json.loads((build / 'compile_commands.json').read_bytes())
    flags = link.compile_flags(commands, build)
    if [flag for flag in flags if flag.startswith('-O')][-1:] != [options['CMAKE_CXX_FLAGS_RELEASE'].split()[0]]:
        raise ValueError('Unexpected effective WebCore optimization')
    record['cxx_flags_release'] = cache['CMAKE_CXX_FLAGS_RELEASE']
    record['ninja_objects'] = {name: len(record_archive.archive_objects(tools['ninja'], build, env, name))
                               for name in link.engine_names}
    record['graph'] = {name: link.sha(build / name) for name in
                       ('build.ninja', 'compile_commands.json', 'CMakeCache.txt', 'cmakeconfig.h')}


def configure(args, record):
    inputs = link.input_set()
    record['builder_sha256'] = inputs.bind(Path(__file__))
    source = prepared_source(args.prepared, inputs, record)
    drivers = args.build / 'xos'
    if (source / 'cmakelists.TXT').exists() or (args.build / 'XOS').exists():
        raise ValueError('WebKit source and build require a case-sensitive filesystem')
    kit = args.sdk_kit
    icu = load_icu_target(args.icu_target, kit / 'sdk', kit / 'profile.json')
    profile, _ = link.metadata_snapshot(kit / 'profile.json', icu['sdk_profile_sha256'])
    for key in ('sdk_profile_sha256', 'sdk_manifest_sha256', 'sdk_tree_sha256'):
        record[key] = icu[key]
    tools = {}
    for name, digest in icu['tools'].items():
        executable = Path(link.tool_identity(name)['path'])
        inputs.bind(executable, digest)
        tools[name.removeprefix('x86_64-elf-')] = executable
    for name in ('cmake', 'ninja'):
        tool = link.tool_identity(name)
        if tool.get('version_exit_code') != 0:
            raise ValueError(f'{name} unavailable')
        tools[name] = Path(tool['path'])
        record[name + '_sha256'] = inputs.bind(tools[name], tool['sha256'])
    receipts = target_receipts(args, icu, inputs, record)
    paths, prefixes, libraries = dependency_paths(args, source, receipts, inputs, record, tools['ar'])
    options = cmake_options(args, tools, paths, prefixes)
    # Compiler and sysroot changes invalidate try_compile results. Reconfigure
    # in place only when the build belongs to the same source and kit.
    owner = drivers / 'inputs.sha256'
    identity = [source, kit, record['sdk_profile_sha256'], record['sdk_manifest_sha256'], *prefixes]
    identity.extend((record['software_lock_sha256'], options['USE_SKIA_ENCODERS']))
    signature = sha256(b'\0'.join(os.fsencode(item) for item in identity)).hexdigest() + '\n'
    if (args.build / 'CMakeCache.txt').exists() and (not owner.is_file() or owner.read_text() != signature):
        raise ValueError('Existing CMake cache belongs to different inputs')
    write_changed(owner, signature)
    host_unifdef(source, drivers, record)
    env, script = compiler_environment(kit / 'sdk/sysroot', drivers, tools,
                                       profile['sdk_binding']['cxx_runtime']['include_directories'])
    configure_graph(args, source, tools, env, options, record)
    verify_icu_target(args.icu_target, kit / 'sdk', kit / 'profile.json', icu)
    inputs.recheck()
    write_changed(drivers / 'dependencies.txt', ''.join(str(path) + '\n' for path in libraries))
    write_changed(drivers / 'environment.sh', script)
    record['status'] = 'software_webcore_configured'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in arguments:
        parser.add_argument('--' + name, required=True, type=lambda path: Path(path).absolute())
    parser.add_argument('--thin', action=argparse.BooleanOptionalAction, default=True,
                        help='use thin archives to share Ninja objects (default on)')
    parser.add_argument('--optimize-size', action='store_true',
                        help='use GCC -Os for smaller objects and guest executables')
    args = parser.parse_args()
    for key, value in vars(args).items():
        if isinstance(value, Path) and key != 'build' and args.build.resolve().is_relative_to(value.resolve()):
            parser.error('Use a separate WebCore build directory')
    drivers = args.build / 'xos'
    drivers.mkdir(parents=True, exist_ok=True)
    record = {'status': 'preflight_failed', 'thin': args.thin, 'archive': 'not_run', 'local_page_guest': 'not_run'}
    try:
        configure(args, record)
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{record['status']}: {error}\n")
    finally:
        (drivers / 'configure.json').write_text(json.dumps(record, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
