#!/usr/bin/env python3
"""Read-only audit of immutable foundation evidence, using the repository checker."""
import hashlib
import importlib.util
import io
import json
import fnmatch
from pathlib import Path, PurePosixPath
import posixpath
import re
import subprocess
import sys
import tarfile
from types import SimpleNamespace

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
OUT = Path(__file__).resolve().parent
BASE = 'de159d25f28235011c002fcd040b34cdc173ed52'
FINAL = '259b4b962ba48e509e72332fe1e74bb4520ec1c8'


def git(*args):
    return subprocess.check_output(['git', '-C', str(ROOT), *args])


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


verifier = module('frozen_index_verifier', 'scripts/verify_evidence_index.py')
checker = module('frozen_report_checker', 'tests/report_manifest_check.py')


class Snapshot:
    def __init__(self, revision):
        self.reader = verifier.git_reader(ROOT, revision)
        self.commit = self.reader.commit
        self.entries = {}
        for record in filter(None, git('ls-tree', '-rzt', '--full-tree', self.commit).split(b'\0')):
            metadata, name = record.split(b'\t', 1)
            mode, kind, oid = metadata.decode().split()
            self.entries[name.decode()] = {'mode': mode, 'kind': kind, 'oid': oid}

    def path(self, path):
        return GitPath(self, PurePosixPath(path))

    def close(self):
        self.reader.close()


class GitPath:
    """Only the filesystem Path methods used by the unmodified evidence checker."""
    def __init__(self, snapshot, path):
        self.snapshot, self.path = snapshot, path

    def __truediv__(self, value):
        return GitPath(self.snapshot, self.path / value)

    def __eq__(self, other):
        return isinstance(other, GitPath) and self.snapshot is other.snapshot and self.path == other.path

    def __lt__(self, other):
        return self.path < other.path

    def __hash__(self):
        return hash((id(self.snapshot), self.path))

    @property
    def name(self):
        return self.path.name

    @property
    def parent(self):
        return GitPath(self.snapshot, self.path.parent)

    @property
    def suffix(self):
        return self.path.suffix

    def resolve(self):
        return GitPath(self.snapshot, PurePosixPath(posixpath.normpath(str(self.path))))

    def exists(self):
        return bool(self.entry())

    def entry(self):
        return self.snapshot.entries.get(self.path.as_posix(), {})

    def is_dir(self):
        return self.entry().get('kind') == 'tree'

    def is_file(self):
        return self.entry().get('mode') in ('100644', '100755')

    def is_symlink(self):
        return self.entry().get('mode') == '120000'

    def iterdir(self):
        return (self.snapshot.path(name) for name in self.snapshot.entries
                if PurePosixPath(name).parent == self.path)

    def rglob(self, pattern):
        prefix = self.path.as_posix() + '/'
        return (self.snapshot.path(name) for name in self.snapshot.entries
                if name.startswith(prefix) and fnmatch.fnmatch(PurePosixPath(name).name, pattern))

    def glob(self, pattern):
        return (path for path in self.iterdir() if fnmatch.fnmatch(path.name, pattern))

    def relative_to(self, other):
        return self.path.relative_to(other.path)

    def read_bytes(self):
        return self.snapshot.reader.read(self.path)

    def read_text(self):
        return self.read_bytes().decode('utf-8')


original_tar_open = tarfile.open


def archive_open(name, mode):
    if isinstance(name, GitPath):
        return original_tar_open(fileobj=io.BytesIO(name.read_bytes()), mode=mode)
    return original_tar_open(name, mode)


checker.tarfile = SimpleNamespace(open=archive_open, TarError=tarfile.TarError)


def save(name, value):
    (OUT / name).write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n')


def report_dirs(snapshot):
    return {p.name: p for p in snapshot.path('docs/reports').iterdir() if p.is_dir()}


def main():
    snapshots = [Snapshot(BASE), Snapshot(FINAL)]
    baseline, final = snapshots
    try:
        checker_path = 'tests/report_manifest_check.py'
        checker_bytes = final.path(checker_path).read_bytes()
        assert baseline.path(checker_path).read_bytes() == checker_bytes == (ROOT / checker_path).read_bytes()
        assert not [name for name, item in final.entries.items()
                    if name.startswith('docs/reports/') and item['mode'] == '120000']
        results = [checker.check_reports(snapshot.path('docs/reports')) for snapshot in snapshots]
        for name, snapshot, result in zip(('manifest_baseline.json', 'manifest_final.json'), snapshots, results):
            save(name, {'revision': snapshot.commit, **result})

        base_dirs, final_dirs = map(report_dirs, snapshots)
        historical_failures = []
        for failure in results[0]['failures']:
            name = failure.split(':', 1)[0]
            prefix = 'docs/reports/' + name + '/'
            before, after = base_dirs[name].entry(), final_dirs[name].entry()
            historical_failures.append({
                'directory': name, 'failure': failure,
                'baseline_tree': before['oid'], 'final_tree': after['oid'],
                'unchanged': before == after,
                'tracked_leaf_files': sum(item['kind'] == 'blob' for path, item in baseline.entries.items()
                                          if path.startswith(prefix)),
            })
        changed_existing = [name for name in sorted(base_dirs)
                            if name not in final_dirs or base_dirs[name].entry() != final_dirs[name].entry()]
        new_dirs = sorted(set(final_dirs) - set(base_dirs))
        round_dirs = []
        for name, path in sorted(final_dirs.items()):
            match = re.match(r'^(f0[1-9])_', name)
            if not match:
                continue
            manifest = json.loads((path / 'manifest.json').read_text())
            files = manifest['files']
            round_dirs.append({
                'module': match.group(1).upper(), 'directory': name,
                'tree': path.entry()['oid'], 'leaf_files': len(files),
                'status': 'PASS' if name in results[1]['compliant'] else 'FAIL',
                'baseline_present': name in base_dirs,
                'unchanged_from_baseline': name in base_dirs and path.entry() == base_dirs[name].entry(),
                'manifest_sha256': hashlib.sha256((path / 'manifest.json').read_bytes()).hexdigest(),
            })
        assert len(results[0]['failures']) == 19
        assert results[0]['failures'] == results[1]['failures']
        assert all(item['unchanged'] for item in historical_failures)
        assert not changed_existing
        assert all(item['status'] == 'PASS' for item in round_dirs)
        assert {item['module'] for item in round_dirs} == {f'F0{n}' for n in range(1, 10)}
        summary = {
            'status': 'PASS_WITH_UNCHANGED_HISTORICAL_FORMAT_FAILURES',
            'baseline': baseline.commit, 'final': final.commit,
            'checker_sha256': hashlib.sha256(checker_bytes).hexdigest(),
            'checker_method': 'Unmodified report_manifest_check.check_reports over immutable Git tree path adapters; legacy tar contents read from Git blobs.',
            'symlinked_evidence_entries': 0,
            'baseline_report_directories': len(base_dirs), 'final_report_directories': len(final_dirs),
            'baseline_compliant': len(results[0]['compliant']), 'final_compliant': len(results[1]['compliant']),
            'baseline_grandfathered': len(results[0]['grandfathered']), 'final_grandfathered': len(results[1]['grandfathered']),
            'historical_failure_count': len(results[0]['failures']),
            'historical_failing_directory_count': len({row['directory'] for row in historical_failures}),
            'historical_legacy_schema_failures': sum('manifest must be' in row['failure'] for row in historical_failures),
            'historical_legacy_entry_format_failures': sum('unsafe path or invalid hash' in row['failure'] for row in historical_failures),
            'failure_lists_equal': results[0]['failures'] == results[1]['failures'],
            'changed_existing_report_directories': changed_existing, 'new_report_directories': new_dirs,
            'round_directory_count': len(round_dirs), 'round_indexed_leaf_files': sum(row['leaf_files'] for row in round_dirs),
            'round_directories': round_dirs, 'historical_failures': historical_failures,
            'qualification_scope': 'Evidence integrity and retained identities only; this audit does not rerun guest tests or transfer historical qualifications to the combined source.',
        }
        save('evidence_summary.json', summary)
        print(json.dumps({key: value for key, value in summary.items() if key not in ('round_directories', 'historical_failures')}, indent=2))
    finally:
        for snapshot in snapshots:
            snapshot.close()


if __name__ == '__main__':
    main()
