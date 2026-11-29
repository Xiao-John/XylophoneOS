#!/usr/bin/env python3
"""Run existing document/ABI checks against one immutable Git tree."""
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path, PurePosixPath
import sys

sys.dont_write_bytecode = True
OUT = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('frozen_evidence', OUT / 'audit_frozen_evidence.py')
frozen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(frozen)


def main():
    snapshot = frozen.Snapshot(frozen.FINAL)
    try:
        checker_paths = ('tests/docs_consistency.py', 'tests/abi_doc_consistency.py')
        for path in checker_paths:
            assert (frozen.ROOT / path).read_bytes() == snapshot.path(path).read_bytes()
        docs = frozen.module('frozen_docs_checker', checker_paths[0])
        abi = frozen.module('frozen_abi_checker', checker_paths[1])
        docs.ROOT = abi.ROOT = snapshot.path('.')

        def frozen_live_markdown():
            paths = []
            for name, entry in snapshot.entries.items():
                path = PurePosixPath(name)
                if entry['kind'] != 'blob' or path.suffix != '.md':
                    continue
                if name.startswith('docs/'):
                    parts = path.relative_to('docs').parts
                    if 'reports' not in parts and ('releases' not in parts or path.name == 'next_release.md'):
                        paths.append(snapshot.path(name))
                elif name in ('AGENTS.md', 'README.md') or name.startswith('src/ports/'):
                    paths.append(snapshot.path(name))
            return sorted(paths)

        docs.live_markdown = frozen_live_markdown
        report = {'status': 'passed', 'local_links': docs.check_links(),
                  'allocated_syscalls': docs.check_registry(), 'history_sources': docs.check_provenance()}
        frozen.save('frozen_docs_report.json', report)
        assert report == json.loads((OUT / 'docs/docs_report.json').read_text())
        previous_argv = sys.argv
        output = io.StringIO()
        try:
            sys.argv = ['abi_doc_consistency.py', '--output-dir', str(OUT / 'frozen_abi')]
            with contextlib.redirect_stdout(output):
                abi.main()
        finally:
            sys.argv = previous_argv
        (OUT / 'frozen_abi_stdout.log').write_text(output.getvalue())
        assert (OUT / 'frozen_abi/abi_doc_report.json').read_bytes() == (OUT / 'abi/abi_doc_report.json').read_bytes()
        binding = {'revision': snapshot.commit,
                   'revision_tree': frozen.git('rev-parse', snapshot.commit + '^{tree}').decode().strip(),
                   'method': 'Existing checker functions run over immutable Git paths; live_markdown enumerates only that committed tree. ABI main uses the same immutable ROOT and a separate output directory.',
                   'status': 'PASS', 'agrees_with_initial_clean_checkout_checks': True,
                   'future_untracked_reports_and_worklogs': 'excluded by immutable-tree enumeration',
                   'checker_sha256': {path: hashlib.sha256(snapshot.path(path).read_bytes()).hexdigest() for path in checker_paths},
                   'local_links': report['local_links'], 'allocated_syscalls': report['allocated_syscalls'],
                   'history_sources': report['history_sources'], 'current_abi_table_items': 27}
        frozen.save('documentation_binding.json', binding)
        print(json.dumps(binding, indent=2))
    finally:
        snapshot.close()


if __name__ == '__main__':
    main()
