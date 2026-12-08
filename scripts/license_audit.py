# SPDX-License-Identifier: Apache-2.0
"""Check registered notice materials and exact SDK copies; not a legal/member audit."""
import argparse
import json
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

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,default=ROOT/'build')
    args=parser.parse_args()
    build=args.build.resolve(strict=True); sdk=build/'sdk'
    manifest=json.loads((sdk/'manifest.json').read_text())
    archive_provenance = verify_bundle(sdk, manifest.get('archive_provenance'),
                                      allowed_legacy=('lib/libc.a', 'lib/libm.a'))
    components=load_components(ROOT)
    component_sources={}
    checked={}
    for relative,digest in manifest['licenses'].items():
        if regular_sha256(sdk,relative,label='SDK license')!=digest:
            raise SystemExit(f'SDK license hash mismatch: {relative}')
        source=relative if relative not in ('licenses/newlib.txt',) else 'src/third_party/newlib/COPYING.NEWLIB'
        if regular_sha256(ROOT,source,label='repository license')!=digest:
            raise SystemExit(f'SDK source notice mismatch: {relative}')
        checked[relative]=digest
    required={'LICENSE','NOTICE','licenses/mit_legacy.txt','licenses/legacy_mit_files.json',
              'licenses/fatfs.txt','licenses/newlib.txt','licenses/components.json'}
    if not required<=checked.keys():raise SystemExit('Missing required SDK notices')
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
            component_sources[relative]=provenance['license']
    legacy=set(json.loads((ROOT/'licenses/legacy_mit_files.json').read_text())['files'])
    built=json.loads((build/'manifest.json').read_text())
    new_sources=[]
    for relative in built['sources']:
        if relative.startswith(('src/third_party/','licenses/')) or relative in legacy:continue
        if Path(relative).suffix not in ('.cpp','.hpp','.py','.asm','.c','.h','.s','.sh','.ld'):continue
        if relative in component_sources:
            new_sources.append(relative)
            continue
        if 'SPDX-License-Identifier: Apache-2.0' not in (ROOT/relative).read_text():
            raise SystemExit(f'New source missing Apache-2.0 identifier: {relative}')
        new_sources.append(relative)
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
    except UnsafeReleaseInput as error:
        raise SystemExit('Unsafe release input: ' + str(error)) from error
