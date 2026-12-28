#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Capture and replay the 15 static command-line programs on the Desktop ISO."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

import collect_release_dash_relink as dash
import relink_release_daily as daily
import relink_release_xypm as single
from xos_app import check, sdk_notices
from xypm_format import canonical, confined, load_json, require, sha_file
from xypm_sdk_profile import verify_profile

root = Path(__file__).resolve().parents[1]


def capture_manager(project, kit, profile, stock, work):
    project, app, built = check(project.resolve(), kit / 'sdk', profile)
    require(app['id'] == 'xos.xypm' and built == load_json(stock / 'build_receipt.json')
            and built['output_sha256'] == sha_file(stock / 'xypm.elf'), 'xypm source or ELF differs')
    inputs = work / 'inputs.json'
    inputs.write_bytes(canonical(built['inputs']))
    elf = work / 'xypm'
    sources = [arg for item in app['sources'] for arg in ('--source', confined(project, item))]
    subprocess.run([sys.executable, root / 'scripts/build_glibc_program.py', '--sdk', kit / 'sdk/sysroot',
                    '--profile', kit / 'profile.json', '--project-inputs', inputs, '--output', elf,
                    '--include-dir', project / 'src', '--cxx', '--stdio-transfer', *sources],
                   cwd=project, check=True)
    backend = load_json(work / 'xypm.build/manifest.json')
    require(sha_file(elf) == built['output_sha256'] == backend['elf_sha256'], 'xypm rebuild differs')
    command, = (s['command'] for s in backend['steps'] if s['name'] == 'link' and s['exit_code'] == 0)
    plan = []
    files = {'project/' + item: confined(project, item) for item in built['inputs']}
    index = command.index('-o')
    for word in command[3:index] + command[index+2:]:
        if word in single.LINK_FLAGS:
            plan.append(word)
            continue
        path = Path(word)
        require(path.suffix in ('.ld', '.o', '.a'), 'unexpected link input')
        if path.is_relative_to(kit / 'sdk/sysroot'):
            name = path.relative_to(kit / 'sdk').as_posix()
        else:
            require(path.parent == work / 'xypm.build' and path.suffix == '.o', 'unexpected object')
            name = 'objects/' + path.name
        files[name] = path
        plan.append({'file': name})
    require(single.LIBC in files, 'missing static runtime')
    return plan, files


def capture_tools(args, stage, temp):
    kit = args.kit.resolve(strict=True)
    sdk = kit / 'sdk'
    profile = load_json(kit / 'profile.json')
    binding = verify_profile(profile, 'glibc', sdk)
    dash_receipt = load_json(args.dash_work / 'manifest.json')
    require(binding['profile_sha256'] == dash_receipt['sdk_profile_binding']['profile_sha256'],
            'Dash belongs to another kit')
    # Automake normally prints only "CCLD dash". Expand the configured rule
    # without touching the original objects, then require a byte-identical link.
    recipe_log = temp / 'dash_rule.txt'
    recipe_log.write_bytes(subprocess.check_output(['make', '-n', '-W', 'main.o', 'V=1', 'dash'],
                                                  cwd=args.dash_work / 'build/src'))
    plans = {'dash': dash.link_inputs(recipe_log, dash_receipt, args.dash_work, sdk / 'sysroot'),
             'xypm': capture_manager(args.manager, kit, profile, args.stock, temp)}
    runtime = load_json(args.stock / 'runtime/manifest.json')
    archive = args.stock / 'daily.xpk'
    runtime_bytes, executables, notices = daily.package_files(archive, profile, sha_file(archive))
    require(runtime_bytes == canonical(runtime) and len(executables) == len(runtime['tools']) == 13,
            'daily XPK and runtime differ')
    daily_sources, programs, recipe = {}, {}, None
    artifacts = load_json(sdk / 'manifest.json')['artifacts']
    for tool in runtime['tools']:
        name = tool['name']
        require(executables[tool['guest_path'].lstrip('/')] == (tool['elf_sha256'], tool['size']),
                'daily executable differs from its package')
        work = args.stock / 'tools' / (name + '.build')
        plan, files = daily.link_inputs(load_json(work / 'manifest.json'), name, sdk / 'sysroot', artifacts, work)
        require(recipe is None or plan == recipe, 'different daily link plans')
        recipe = plan
        daily_sources.update(files)
        programs[name] = {k: tool[k] for k in ('debug_sha256', 'elf_sha256', 'size')}
    plans['daily'] = recipe, daily_sources
    for name, (plan, files) in plans.items():
        dest = stage / name
        tools = daily.BUILD_TOOLS if name == 'daily' else (single.DRIVERS[name][1], 'as', 'ld', 'objcopy')
        manifest = {'plan': plan, 'tools': {t: sha_file(Path(shutil.which('x86_64-elf-' + t))) for t in tools}}
        if name == 'daily':
            for filename, data in notices.items():
                target = dest / 'licenses/package' / filename
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
            manifest.update(format=daily.FORMAT + '_desktop', programs=programs, daily_xpk_sha256=sha_file(archive))
        else:
            full = args.dash_work / 'build/src/dash.runtime' if name == 'dash' else args.stock / 'xypm.elf'
            require(name != 'dash' or sha_file(full) == dash_receipt['sha256'], 'Dash ELF differs')
            public = temp / (name + '.elf')
            subprocess.run(['x86_64-elf-objcopy', '--strip-debug', full, public], check=True)
            manifest.update(format=single.DRIVERS[name][0] + '_desktop', reference=sha_file(public))
        files.update({'licenses/sdk/' + filename: path for path, filename in
                      sdk_notices(sdk, profile, 'cpp' if name == 'xypm' else 'c')})
        for filename, path in files.items():
            target = dest / filename
            target.parent.mkdir(parents=True, exist_ok=True)
            if target.suffix in ('.a', '.o'):
                subprocess.run(['x86_64-elf-objcopy', '--strip-debug', path, target], check=True)
            else:
                shutil.copyfile(path, target)
        manifest['files'] = {p.relative_to(dest).as_posix(): sha_file(p)
                             for p in sorted(dest.rglob('*')) if p.is_file()}
        metadata = dest / 'manifest.json'
        metadata.write_bytes(canonical(manifest))
        replay = argparse.Namespace(materials=dest, sha256=sha_file(metadata), program=name,
                                    output=temp / ('linked_' + name), libc=None, libc_sha256=None)
        (daily.relink if name == 'daily' else single.relink)(replay)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kit', 'stock', 'dash-work', 'manager', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    require(not args.output.exists() and not args.output.is_symlink(), 'choose new materials directory')
    with TemporaryDirectory(dir=args.output.parent.resolve()) as folder:
        temp = Path(folder)
        capture_tools(args, temp / 'materials', temp)
        (temp / 'materials').rename(args.output)


if __name__ == '__main__':
    main()
