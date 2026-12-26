# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check registered notice materials and exact SDK copies; not a legal/member audit."""
import argparse
import json
import subprocess
import os
from license_policy import load_policy, check_source, is_source
from pathlib import Path
from archive_member_map import verify_bundle
from release_inputs import UnsafeReleaseInput, load_components, read_regular, regular_sha256

ROOT = Path(__file__).resolve().parents[1]

def load_open_items():
    """Single register of open license items; the audit output derives from it."""
    data=json.loads((ROOT/'licenses/open_items.json').read_text())
    if data.get('version')!=1 or not isinstance(data.get('items'),list):
        raise SystemExit('licenses/open_items.json: expected version 1 with items[]')
    statuses=set(data.get('statuses',{}))
    listing=[]
    for item in data['items']:
        ident=item.get('id','<no id>')
        for field in ('id','status','scope','summary','evidence'):
            if not item.get(field):raise SystemExit(f'open_items: {ident} missing {field}')
        if item['status'] not in statuses:
            raise SystemExit(f'open_items: {ident} has unknown status {item["status"]!r}')
        if item['status']=='open' and not item.get('exit_condition'):
            raise SystemExit(f'open_items: {ident} is open but has no exit_condition')
        if item['status']=='deferred' and not (item.get('trigger') or item.get('exit_condition')):
            raise SystemExit(f'open_items: {ident} is deferred but names no trigger')
        if item['status']=='not_applicable' and not item.get('reason'):
            raise SystemExit(f'open_items: {ident} is not_applicable but has no reason')
        evidence=ROOT/item['evidence']
        if not evidence.exists():raise SystemExit(f'open_items: {ident} evidence missing: {item["evidence"]}')
        if evidence.is_dir() and item['evidence'].startswith('docs/reports/') and not (evidence/'manifest.json').is_file():
            raise SystemExit(f'open_items: {ident} evidence lacks flat manifest.json: {item["evidence"]}')
        listing.append({k:item[k] for k in ('id','status','scope','evidence')})
    return listing

def legacy_changed(root, relative, legacy_data):
    hashes = legacy_data.get('source_sha256')
    if not isinstance(hashes, dict) or relative not in hashes:
        raise ValueError(f'legacy MIT baseline hash missing: {relative}')
    digest = hashes[relative]
    if not isinstance(digest, str) or len(digest) != 64 or any(c not in '0123456789abcdef' for c in digest):
        raise ValueError(f'invalid legacy MIT baseline hash: {relative}')
    return regular_sha256(root, relative, label='legacy MIT source') != digest


def verify_source_snapshot(sources):
    if not isinstance(sources, dict) or not sources:
        raise ValueError('build manifest sources must be a nonempty hash map')
    for relative, digest in sources.items():
        if not isinstance(digest, str) or regular_sha256(ROOT, relative, label='build source') != digest:
            raise ValueError(f'build source snapshot mismatch: {relative}')


def audit_sources(paths, component_sources, exceptions, legacy_data, repository_only=False):
    legacy = set(legacy_data['files'])
    checked, errors = [], []
    for relative in paths:
        if repository_only and not relative.startswith(('src/', 'scripts/', 'tests/', 'experiments/')):
            continue
        if relative.startswith(('src/third_party/', 'licenses/', 'localpilot/')):
            continue
        path = ROOT / relative
        if path.suffix not in ('.cpp', '.hpp', '.py', '.asm', '.c', '.h', '.s', '.S', '.sh', '.ld') and (path.suffix or not os.access(path, os.X_OK)):
            continue
        content = read_regular(ROOT, relative, label='source').decode('utf-8', errors='replace')
        if not is_source(relative, content):
            continue
        if relative in component_sources and component_sources[relative] is None:
            checked.append(relative)
            continue
        changed = {relative} if relative in legacy and legacy_changed(ROOT, relative, legacy_data) else set()
        error = check_source(relative, content, exceptions, component_sources, legacy, changed)
        if error:
            errors.append(error)
        checked.append(relative)
    if errors:
        raise SystemExit('Source license errors:\n' + '\n'.join(errors))
    return checked


def required_notices(checked):
    required={'LICENSE','NOTICE','licenses/mit_legacy.txt','licenses/legacy_mit_files.json',
              'licenses/apache_2_0_legacy.txt','licenses/mitnc_exceptions.json',
              'licenses/fatfs.txt','licenses/newlib.txt','licenses/components.json'}
    missing = required - checked.keys()
    if missing:
        raise SystemExit('Missing required SDK notices: ' + ', '.join(sorted(missing)))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,default=ROOT/'build')
    parser.add_argument('--repository-only', action='store_true', help='check tracked repository sources without an SDK')
    args=parser.parse_args()
    exceptions=load_policy(ROOT)
    components=load_components(ROOT)
    component_sources={}
    for component in components['components']:
        for relative in component.get('notices',[]):
            regular_sha256(ROOT,relative,label='registered notice')
        for relative,digest in component.get('artifact_sha256',{}).items():
            if regular_sha256(ROOT,relative,label='registered component')!=digest:
                raise SystemExit(f'Registered component changed: {relative}')
        for relative,identifier in component.get('source_files',{}).items():
            if relative in component_sources:raise SystemExit(f'Duplicate registered component source: {relative}')
            source=read_regular(ROOT,relative,label='registered component source').decode('utf-8')
            if f'SPDX-License-Identifier: {identifier}' not in source:
                raise SystemExit(f'Component source SPDX mismatch: {relative}')
            component_sources[relative]=identifier
        for relative, provenance in component.get('vendored_source_files', {}).items():
            if relative in component_sources: raise SystemExit(f'Duplicate registered component source: {relative}')
            upstream=Path(component['path'])/'upstream'
            if not Path(relative).is_relative_to(upstream):
                raise SystemExit(f'Vendored source is not an existing upstream file: {relative}')
            if regular_sha256(ROOT,relative,label='vendored component source')!=provenance['sha256']:
                raise SystemExit(f'Vendored source SHA mismatch: {relative}')
            if provenance['notice'] not in component['notices']:
                raise SystemExit(f'Vendored source lacks its registered notice: {relative}')
            regular_sha256(ROOT,provenance['notice'],label='vendored component notice')
            if provenance['license'] not in ('MIT',):
                raise SystemExit(f'Unreviewed vendored source declaration: {relative}')
            component_sources[relative]=None  # vendored bytes verified against the registered hash
    legacy_data=json.loads((ROOT/'licenses/legacy_mit_files.json').read_text())
    if args.repository_only:
        result=subprocess.run(['git', '-C', str(ROOT), 'ls-files', '-z', '--'], check=True, stdout=subprocess.PIPE)
        paths=[path for path in result.stdout.decode('utf-8').split('\0') if path]
        new_sources=audit_sources(paths, component_sources, exceptions, legacy_data, repository_only=True)
        print(f'PASS: {len(new_sources)} tracked repository sources checked')
        return
    build=args.build.resolve(strict=True); sdk=build/'sdk'
    manifest=json.loads((sdk/'manifest.json').read_text())
    archive_provenance = verify_bundle(sdk, manifest.get('archive_provenance'),
                                      allowed_legacy=('lib/libc.a', 'lib/libm.a'))
    checked={}
    for relative,digest in manifest['licenses'].items():
        if regular_sha256(sdk,relative,label='SDK license')!=digest:
            raise SystemExit(f'SDK license hash mismatch: {relative}')
        source=relative if relative not in ('licenses/newlib.txt',) else 'src/third_party/newlib/COPYING.NEWLIB'
        if regular_sha256(ROOT,source,label='repository license')!=digest:
            raise SystemExit(f'SDK source notice mismatch: {relative}')
        checked[relative]=digest
    required_notices(checked)
    built=json.loads((build/'manifest.json').read_text())
    verify_source_snapshot(built['sources'])
    new_sources=audit_sources(built['sources'], component_sources, exceptions, legacy_data)
    listing=load_open_items()
    active=[item['id'] for item in listing if item['status']=='open']
    report={'build_id' :manifest['build_id'],'status':'passed','scope':'registered_materials_and_sdk_copies',
            'files':checked,'new_sources':new_sources,'not_completed':active,
            'archive_provenance': archive_provenance,
            'open_items':listing,
            'open_items_register':'licenses/open_items.json',
            'review_reports':{
                'newlib_member_mapping':'docs/reports/newlib_member_license_20261103/',
                'gnu_seed_distribution_review':'docs/reports/gnu_seed_distribution_20261103/',
                'qt_static_distribution_review':'docs/reports/qt_static_distribution_20261103/'},
            'review_limits':['member mapping is declaration extraction, not a legal opinion',
                             'qt static redistribution remains NOT_GRANTED (see review report)',
                             'legacy dependency mappings retain their historical derived status; captured mappings do not grant distribution rights']}
    (build/'license_report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(f"PASS: {len(checked)} license materials | build {manifest['build_id']} | "
          f"open license items: {len(active)} -> {', '.join(active) if active else 'none'} "
          f"(register: licenses/open_items.json)")
if __name__=='__main__':
    try:
        main()
    except (UnsafeReleaseInput, ValueError) as error:
        raise SystemExit('Unsafe release input: ' + str(error)) from error
