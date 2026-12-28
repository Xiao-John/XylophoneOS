#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build one XOS Qt reader with the verified software WebCore and Widgets kit."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

import build_platform
from compile_webcore import compile_units
import link_local_page as link

sys.path.insert(0, str(link.root / 'src/ports/aurora_desktop/glibc'))
import widgets_kit
from xypm_sdk_profile import metadata_snapshot

ui = link.page / 'qt_viewport'
program = 'clarke_reader.elf'
qt_modules = set(widgets_kit.MODULES) - {'BundledFreetype', 'BundledHarfbuzz'}
helpers = [Path(__file__), Path(link.__file__), Path(build_platform.__file__), Path(widgets_kit.__file__),
           link.page / 'compile_webcore.py', link.page / 'record_archive.py',
           link.root / 'src/ports/qt6/quick/quick_kit.py', link.root / 'src/ports/qt6/quick/build_app.py']
sources = [ui / name for name in ('CMakeLists.txt', 'main.cpp', 'page.cpp', 'page.hpp', 'view.hpp')]
sources += [link.page / 'offline_viewport.hpp', link.page / 'offline_page_strategy.hpp',
            link.page / 'offline_platform/offline_fonts.hpp', link.page / 'offline_platform/page_options.hpp',
            link.fixtures / 'viewport.html']


def source_inputs(base, inputs):
    qt = base / 'src/ports/qt6'
    qpa = [qt / name for name in ('glibc/glibc_toolchain.cmake', 'glibc/xos_qpa.cmake',
                                  'cmake/Platform/XOS.cmake', 'qpa/qxos.cpp', 'qpa/xos.json', 'source_lock.json')]
    qpa.extend(sorted((qt / 'runtime').glob('*.[ch]*')))
    for headers in ('src/user/include/xos', 'src/shared/include/xos'):
        qpa.extend(sorted(file for file in (base / headers).iterdir() if file.is_file()))
    return {'sources': {str(file.relative_to(link.root)): inputs.bind(file) for file in helpers + sources},
            'qt_port': {str(file.relative_to(base)): inputs.bind(file) for file in qpa}}


def verify_widgets(kit, digest, sdk, inputs):
    profile, _ = metadata_snapshot(sdk / 'profile.json')
    verified = widgets_kit.verify_kit(kit, digest, inputs.bind(sdk / 'sdk/manifest.json'),
                                     inputs.bind(sdk / 'profile.json'), profile_id=profile['id'])
    manifest, _ = metadata_snapshot(kit / 'manifest.json', verified)
    inputs.bind(kit / 'manifest.json', verified)
    if not manifest.get('target_receipt_sha256'):
        raise ValueError('Expected a Widgets kit with target build provenance')
    prefix, host, font = widgets_kit.kit_paths(kit)
    return {'widgets_kit_sha256': verified,
            'widgets_target_sha256': inputs.bind(kit / 'target_receipt.json', manifest['target_receipt_sha256']),
            'qt_font_sha256': inputs.bind(font, build_platform.font_sha256),
            'qt_inputs': {key: inputs.bind(path) for key, path in widgets_kit.installed_inputs(prefix, host).items()}}


def qt_tools(sdk, tools, inputs, receipt):
    manifest, _ = metadata_snapshot(sdk / 'sdk/manifest.json', receipt['sdk_manifest_sha256'])
    for name in ('gcc', 'ranlib'):
        full = 'x86_64-elf-' + name
        identity = link.tool_identity(full)
        if identity.get('version_exit_code') != 0:
            raise ValueError('Missing compiler tool ' + full)
        tools[name] = Path(identity['path'])
        receipt['target_tools'][full] = inputs.bind(tools[name], manifest['tools'][full]['sha256'])
    receipt['host_tools'] = {}
    for name in ('cmake', 'ninja'):
        identity = link.tool_identity(name)
        if identity.get('version_exit_code') != 0:
            raise ValueError('Missing host build tool ' + name)
        tools[name] = Path(identity['path'])
        receipt['host_tools'][name] = {'version': identity['version'], 'sha256': inputs.bind(tools[name])}


def verify_trace(lines, directory, inputs, archives, qt, runtime):
    # GNU ld --trace names each archive it opened. In particular the Qt
    # bundled font archives must not be mixed with WebCore's builds.
    expected = {path.resolve() for path in [*archives, *runtime, *(qt[name] for name in qt_modules)]}
    qpa = directory / 'libclarke_reader_xos_qpa.a'
    expected.add(qpa.resolve())
    order = []
    for item in lines:
        if item.startswith('[') or not item.endswith('.a'):
            continue
        resolved = (directory / item).resolve(strict=True)
        if resolved not in expected:
            raise ValueError('Unexpected static link input: ' + resolved.name)
        if resolved not in order:
            order.append(resolved)
    if set(order) != expected:
        raise ValueError('Missing static link inputs: ' + ', '.join(sorted(f.name for f in expected - set(order))))
    return {'link_order': [item.name for item in order], 'qpa_sha256': inputs.bind(qpa)}


def qt_build(args, work, inputs, receipt, tools, env, binding, objects, archives, runtime):
    prefix, host, font = widgets_kit.kit_paths(args.widgets_kit)
    expected = widgets_kit.installed_inputs(prefix, host)
    directory = work / 'qt'
    packages = prefix / 'lib/cmake'
    binutils = work / 'binutils'
    binutils.mkdir()
    for tool in ('as', 'ld'):
        (binutils / tool).symlink_to(tools[tool])
    variables = {
        'CMAKE_BUILD_TYPE': 'Release', 'CMAKE_MAKE_PROGRAM': tools['ninja'],
        'CMAKE_FIND_USE_PACKAGE_REGISTRY': 'OFF', 'CMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY': 'OFF',
        'CMAKE_TOOLCHAIN_FILE': packages / 'Qt6/qt.toolchain.cmake',
        'QT_CHAINLOAD_TOOLCHAIN_FILE': args.xos_source / 'src/ports/qt6/glibc/glibc_toolchain.cmake',
        'XOS_GLIBC_SDK': args.sdk_kit / 'sdk/sysroot', 'XOS_GLIBC_TOOLS': binutils,
        'XOS_SOURCE_ROOT': args.xos_source, 'XOS_GLIBC_CC': tools['gcc'], 'XOS_GLIBC_CXX': tools['g++'],
        'XOS_GLIBC_AR': tools['ar'], 'XOS_GLIBC_RANLIB': tools['ranlib'],
        'XOS_GLIBC_CXX_INCLUDES': ';'.join(binding['cxx_runtime']['include_directories']),
        'QT_HOST_PATH': host, 'CLARKE_FONT': font, 'CLARKE_OBJECTS': ';'.join(map(str, objects)),
    }
    if archives:
        variables['CLARKE_ARCHIVES'] = ';'.join(map(str, archives))
        for name in ('freetype', 'harfbuzz'):
            library, = [item for item in archives if item.name == 'lib' + name + '.a']
            variables['CLARKE_' + name.upper()] = library
    for module in ('Qt6', *('Qt6' + key for key in widgets_kit.MODULES)):
        variables[module + '_DIR:PATH'] = packages / module
    configure = [tools['cmake'], '-S', ui, '-B', directory, '-G', 'Ninja',
                 *(f'-D{key}={value}' for key, value in variables.items())]
    receipt['configure'] = link.run_logged(configure, env, args.output / 'qt_configure.log')
    if receipt['configure']['exit']:
        raise RuntimeError('Qt configure failed, see qt_configure.log')
    selected = [line.split('=', 1) for line in (directory / 'qt_inputs.txt').read_text().splitlines()]
    if (len(selected) != len(expected) or {key: Path(value).resolve(strict=True) for key, value in selected}
            != {key: value.resolve(strict=True) for key, value in expected.items()}):
        raise ValueError('Qt selected libraries or generators outside the verified Widgets kit')
    target = 'clarke_compile' if args.compile_only else 'clarke_reader'
    command = [tools['cmake'], '--build', directory, '--parallel', str(args.jobs), '--target', target]
    log = args.output / 'qt_build.log'
    receipt['qt_build'] = link.run_logged(command, env, log)
    if receipt['qt_build']['exit']:
        raise RuntimeError('Qt compile or link failed, see qt_build.log')
    receipt['qt_ui_sha256'] = inputs.bind(directory / 'CMakeFiles/clarke_ui.dir/main.cpp.o')
    if args.compile_only:
        receipt['qpa_sha256'] = inputs.bind(directory / 'libclarke_reader_xos_qpa.a')
        return None
    if receipt['qt_build']['log_truncated']:
        raise ValueError('Link trace exceeds bounded log')
    receipt.update(verify_trace(log.read_text().splitlines(), directory, inputs, archives, expected, runtime))
    return directory / program


def build(args, receipt):
    inputs = link.input_set()
    receipt.update(source_inputs(args.xos_source, inputs))
    source, record, libraries = link.configured_graph(args, inputs, receipt)
    test_page = source / 'Source/WebCore/testing/TestPage.cpp'
    receipt['test_page_sha256'] = inputs.bind(test_page)
    paths = []
    if not args.compile_only:
        record, paths = link.archive_inputs(args, record, libraries, inputs, receipt)
    binding, tools = link.bind_sdk(args.sdk_kit, record, inputs, receipt)
    if record['sdk_tree_sha256'] != receipt['sdk_tree_sha256']:
        raise ValueError('Configured SDK differs from caller')
    qt_tools(args.sdk_kit, tools, inputs, receipt)
    widgets = verify_widgets(args.widgets_kit, args.widgets_kit_sha256, args.sdk_kit, inputs)
    receipt.update(widgets)
    group = []
    if not args.compile_only:
        _, _, group, _ = link.link_inputs(args, record, inputs, receipt, binding, tools, paths, libraries)
    archives = [item for item in group if item.name not in link.runtime_names]
    runtime = [item for item in group if item.name in link.runtime_names]
    env, _ = link.clean_build_environment(os.environ)
    for name in ('CMAKE_PREFIX_PATH', 'Qt6_DIR', 'Qt6_ROOT', 'QT_ADDITIONAL_PACKAGES_PREFIX_PATH',
                 'QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH'):
        env.pop(name, None)
    env['LC_ALL'] = 'C'
    with TemporaryDirectory(dir=args.output) as name:
        work = Path(name)
        receipt['status'] = 'compile_failed'
        objects = compile_units(args.build, args.sdk_kit / 'sdk/sysroot', binding, tools,
                                [ui / 'page.cpp', test_page], work, args.output, inputs, receipt, env.copy(),
                                ['-I', test_page.parent], {'page.cpp': (ui / 'page.hpp',)})
        receipt['status'] = 'qt_build_failed'
        linked = qt_build(args, work, inputs, receipt, tools, env, binding, objects, archives, runtime)
        receipt['status'] = 'verification_failed'
        if verify_widgets(args.widgets_kit, args.widgets_kit_sha256, args.sdk_kit, inputs) != widgets:
            raise ValueError('Widgets kit changed during build')
        inputs.recheck()
        if linked is None:
            receipt['status'] = 'compiled_only'
            return
        receipt['program_headers'] = link.verify_elf(linked)
        receipt['elf_sha256'] = link.sha(linked)
        linked.rename(args.output / program)
        receipt['status'] = 'qt_viewport_linked'


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ('sdk-kit', 'prepared', 'build', 'widgets-kit', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    parser.add_argument('--widgets-kit-sha256', required=True)
    parser.add_argument('--xos-source', type=lambda value: Path(value).absolute(), default=link.root,
                        help='XOS tree providing the Qt QPA and headers (defaults to this checkout)')
    parser.add_argument('--platform-target', type=lambda value: Path(value).absolute())
    parser.add_argument('--jobs', type=int, default=1)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--archive-receipt', type=Path)
    mode.add_argument('--compile-only', action='store_true')
    args = parser.parse_args()
    if bool(args.platform_target) == args.compile_only or args.jobs < 1:
        parser.error('Use --platform-target for linking only, and a positive job count')
    if any(args.output.resolve().is_relative_to(path.resolve())
           for path in (args.sdk_kit, args.prepared, args.build, args.platform_target, args.widgets_kit,
                        args.xos_source / 'src', ui) if path is not None):
        parser.error('Choose a fresh output outside input trees')
    args.output.mkdir(parents=True, exist_ok=False)
    receipt = {'status': 'preflight_failed', 'guest': 'not_run', 'compile_only': args.compile_only}
    try:
        build(args, receipt)
    except (ValueError, OSError, KeyError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{receipt['status']}: {error}\n")
    finally:
        (args.output / 'qt_viewport.json').write_text(json.dumps(receipt, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
