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
    'offline_services': ('response_metadata.patch', (
        'platform/network/xos/CertificateInfo.h', 'platform/WebCorePersistentCoders.cpp',
        'platform/graphics/GraphicsLayer.cpp', 'platform/graphics/GraphicsLayerFactory.h',
        'platform/PublicSuffixStore.cpp', 'platform/network/SynchronousLoaderClient.cpp',
        'platform/network/NetworkStorageSession.cpp')),
    'offline_viewport': ('keyboard_events.patch', (
        'page/EventHandler.cpp', 'page/FocusController.cpp', 'page/LocalFrameView.cpp',
        'platform/ScrollView.cpp', 'platform/PlatformKeyboardEvent.cpp', 'platform/PlatformMouseEvent.h',
        'html/HTMLImageElement.cpp', 'platform/graphics/skia/GraphicsContextSkia.cpp')),
}
test_page_components = frozenset(('offline_page_strategy', 'local_accessibility', 'offline_viewport'))
platform_components = test_page_components | {'offline_services'}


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
    if name == 'offline_viewport':
        receipt['viewport_html_sha256'] = inputs.bind(link.fixtures / 'viewport.html')
        receipt['viewport_header_sha256'] = inputs.bind(link.page / 'offline_viewport.hpp')
    if name in test_page_components:
        receipt['offline_page_strategy_sha256'] = inputs.bind(link.page / 'offline_page_strategy.hpp')
        test_page = webcore / 'testing/TestPage.cpp'
        receipt['test_page_sha256'] = inputs.bind(test_page)
        return test_page
    return None


def build_component(args, receipt):
    inputs = link.input_set()
    receipt['builder_sha256'] = inputs.bind(Path(__file__))
    receipt['link_recipe_sha256'] = inputs.bind(Path(link.__file__))
    receipt['archive_reader_sha256'] = inputs.bind(Path(record_archive.__file__))
    source, record, libraries = link.configured_graph(args, inputs, receipt)
    test_page = bind_component(args.component, source, inputs, receipt)
    paths = []
    if not args.compile_only:
        record, paths = link.archive_inputs(args, record, libraries, inputs, receipt)
    link.build_probe(args, record, inputs, receipt, args.component, test_page, paths,
                     expected=libraries, compile_only=args.compile_only)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--component', required=True, choices=components)
    parser.add_argument('--platform-target', type=lambda value: Path(value).absolute(),
                        help='verified offline backend from build_platform.py')
    for name in ('sdk-kit', 'prepared', 'build', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--compile-only', action='store_true', help='check generated headers and fixture compilation')
    mode.add_argument('--archive-receipt', type=Path, help='complete archive.json for this configured build')
    args = parser.parse_args()
    if args.compile_only and args.platform_target:
        parser.error('--compile-only does not take a platform target')
    if not args.compile_only and args.component in platform_components and not args.platform_target:
        parser.error('This component needs --platform-target for linking')
    if any(args.output.resolve().is_relative_to(path.resolve())
           for path in (args.sdk_kit, args.prepared, args.build, args.platform_target) if path is not None):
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
