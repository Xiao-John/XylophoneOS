#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile or link a fixed ClarkE component probe against the configured XOS WebCore graph."""

import argparse
import json
from pathlib import Path
import subprocess

import link_local_page as link
import record_archive

components = {
    'keyed_coding': ('generic_keyed_coding.patch', (
        'platform/generic/KeyedDecoderGeneric.cpp', 'platform/generic/KeyedEncoderGeneric.cpp',
        'Modules/indexeddb/server/IDBSerialization.cpp')),
    'system_fonts': ('software_system_fonts.patch', (
        'platform/glib/SystemSettings.h', 'platform/glib/SystemSettings.cpp',
        'platform/graphics/glib/SystemFontDatabaseGLib.cpp', 'platform/graphics/skia/FontCacheSkia.cpp')),
    'offline_page_strategy': ('offline_resource_handle.patch', ('platform/network/ResourceHandle.cpp',)),
    'pal_services': ('upstream_pal_services.patch', (
        'PAL/pal/system/ClockGeneric.cpp', 'PAL/pal/system/Sound.cpp',
        'PAL/pal/text/KillRing.cpp', 'PAL/pal/text/KillRing.h')),
    'keyboard_events': ('keyboard_events.patch', (
        'platform/PlatformKeyboardEvent.h', 'platform/PlatformKeyboardEvent.cpp',
        'platform/libwpe/PlatformKeyboardEventLibWPE.cpp')),
    'mime_registry': ('mime_registry.patch', (
        'platform/MIMETypeRegistry.h', 'platform/MIMETypeRegistry.cpp', 'platform/xos/mime_registry.cpp')),
    'screen_properties': ('screen_properties.patch', (
        'platform/PlatformScreen.cpp', 'platform/PlatformScreen.h', 'platform/ScreenProperties.h',
        'platform/wpe/PlatformScreenWPE.cpp')),
    'text_breaks': ('text_hyphenation.patch', ('platform/text/Hyphenation.cpp', 'platform/text/Hyphenation.h')),
    'local_accessibility': ('local_accessibility.patch', (
        'accessibility/playstation/AXObjectCachePlayStation.cpp', 'accessibility/xos/local_accessibility.h')),
    'image_resources': ('image_resources.patch', (
        'platform/graphics/ImageAdapter.cpp', 'Resources/missingImage.png', 'Resources/missingImage@2x.png',
        'Resources/missingImage@3x.png', 'Resources/panIcon.png', 'Resources/textAreaResizeCorner.png',
        'Resources/textAreaResizeCorner@2x.png')),
    'network_state': ('network_state.patch', (
        'platform/PlatformStrategies.cpp', 'platform/network/NetworkStateNotifier.h',
        'platform/network/NetworkStateNotifier.cpp')),
    'font_features': ('font_features.patch', ('platform/graphics/skia/FontCustomPlatformDataSkia.cpp',)),
    'local_pasteboard': ('local_pasteboard.patch', (
        'platform/Pasteboard.h', 'platform/Pasteboard.cpp', 'platform/xos/local_pasteboard.cpp',
        'editing/Editor.h', 'editing/Editor.cpp', 'editing/glib/EditorGLib.cpp', 'editing/WebContentReader.h',
        'editing/glib/WebContentReaderGLib.cpp', 'dom/DataTransfer.cpp')),
    'clip_reset': ('clip_reset.patch', (
        'platform/graphics/skia/GraphicsContextSkia.h', 'platform/graphics/skia/GraphicsContextSkia.cpp')),
}
test_page_components = frozenset(('offline_page_strategy', 'local_accessibility'))


def bind_component(name, source, inputs, receipt):
    patch, files = components[name]
    lock, _ = link.metadata_snapshot(link.page / 'source_lock.json', receipt['software_lock_sha256'])
    matching = [item for item in lock['patches'] if item['path'] == 'page/' + patch]
    if len(matching) != 1:
        raise ValueError('Expected one locked component patch: ' + patch)
    selected = matching[0]
    inputs.bind(link.page / patch, selected['sha256'])
    receipt['component_patch'] = selected
    webcore = source / 'Source/WebCore'
    receipt['component_sources'] = {path: inputs.bind(webcore / path) for path in files}
    receipt['fixture_sha256'] = inputs.bind(link.fixtures / (name + '.cpp'))
    receipt['page_owner_sha256'] = inputs.bind(link.webkit / 'threading/page_owner.hpp')
    if name in test_page_components:
        receipt['offline_page_strategy_sha256'] = inputs.bind(link.page / 'offline_page_strategy.hpp')
        test_page = webcore / 'testing/TestPage.cpp'
        receipt['test_page_sha256'] = inputs.bind(test_page)
        return test_page
    return None


def configuration(args, inputs, receipt):
    path = args.build / 'xos/configure.json'
    config, digest = link.metadata_snapshot(path)
    receipt['configure_receipt_sha256'] = inputs.bind(path, digest)
    if config['status'] != 'software_webcore_configured' or config['configure']['exit'] != 0:
        raise ValueError('Expected a successfully configured software WebCore target')
    receipt['configure_recipe_sha256'] = inputs.bind(link.page / 'configure_software.py', config['builder_sha256'])
    # Configuration and archive receipts name these same files differently.
    expected = {key: config[key] for key in ('sdk_profile_sha256', 'sdk_manifest_sha256', 'sdk_tree_sha256',
                                            'prepared_source_manifest_sha256', 'source_archive_sha256')}
    expected['software_source_lock_sha256'] = config['software_lock_sha256']
    for name, key in link.graph_files.items():
        expected[key] = config['graph'][name]
    expected['cmake_config_header_sha256'] = inputs.bind(args.build / 'cmakeconfig.h', config['graph']['cmakeconfig.h'])
    receipt['cmake_config_header_sha256'] = expected['cmake_config_header_sha256']
    source = link.bind_graph_inputs(args, expected, inputs, receipt)
    receipt['source_archive_sha256'] = expected['source_archive_sha256']
    cache = record_archive.read_configuration(args.build, source, args.sdk_kit / 'sdk/sysroot')
    if config.get('skia_encoders', False) is not (cache['USE_SKIA_ENCODERS'] == 'ON'):
        raise ValueError('Skia encoder mode differs from the CMake cache')
    driver = Path(cache['CMAKE_CXX_COMPILER'])
    if driver.name != 'cxx' or inputs.bind(driver) != inputs.bind(link.webkit / 'icu/xos-compiler'):
        raise ValueError('The configured C++ compiler differs from the WebKit SDK driver')
    return source, expected, config['libraries']


def archive_inputs(args, expected, libraries, inputs, receipt):
    record, digest = link.metadata_snapshot(args.archive_receipt)
    receipt['archive_receipt_sha256'] = inputs.bind(args.archive_receipt, digest)
    link.check_configuration(record)
    for key, value in expected.items():
        if record[key] != value:
            raise ValueError('Archive and configuration receipts differ in ' + key)
    path = args.build / 'xos/dependencies.txt'
    receipt['dependencies_sha256'] = inputs.bind(path)
    paths = [Path(line) for line in path.read_text().splitlines()]
    required = link.target_dependencies(record['configuration'].get('skia_encoders', False))
    if (set(libraries) != required or len(paths) != len(required)
            or {item.name for item in paths} != required or any(not item.is_absolute() for item in paths)):
        raise ValueError('Expected the exact configured target libraries')
    if ('configure_receipt_sha256' in record
            and record['configure_receipt_sha256'] != receipt['configure_receipt_sha256']):
        raise ValueError('Archive and configuration receipts differ in configuration identity')
    for item in paths:
        inputs.bind(item, libraries[item.name]['sha256'])
    return record, paths


def build_component(args, receipt):
    inputs = link.input_set()
    receipt['builder_sha256'] = inputs.bind(Path(__file__))
    receipt['link_recipe_sha256'] = inputs.bind(Path(link.__file__))
    receipt['archive_reader_sha256'] = inputs.bind(Path(record_archive.__file__))
    source, record, libraries = configuration(args, inputs, receipt)
    test_page = bind_component(args.component, source, inputs, receipt)
    paths = []
    if not args.compile_only:
        record, paths = archive_inputs(args, record, libraries, inputs, receipt)
    link.build_probe(args, record, inputs, receipt, args.component, test_page, paths,
                     expected=libraries, compile_only=args.compile_only)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--component', required=True, choices=components)
    for name in ('sdk-kit', 'prepared', 'build', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--compile-only', action='store_true', help='check generated headers and fixture compilation')
    mode.add_argument('--archive-receipt', type=Path, help='complete archive.json for this configured build')
    args = parser.parse_args()
    if any(args.output.resolve().is_relative_to(path.resolve()) for path in (args.sdk_kit, args.prepared, args.build)):
        parser.error('Choose a fresh output directory outside the SDK, source and WebCore build')
    args.output.mkdir(parents=True, exist_ok=False)
    stage = 'compile' if args.compile_only else 'link'
    path = args.output / f'{args.component}_{stage}.json'
    receipt = {'status': 'preflight_failed', 'component': args.component, 'compile_only': args.compile_only,
               'local_page': 'not_run', 'guest': 'not_run'}
    try:
        build_component(args, receipt)
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{receipt['status']}: {error}\n")
    finally:
        path.write_text(json.dumps(receipt, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
