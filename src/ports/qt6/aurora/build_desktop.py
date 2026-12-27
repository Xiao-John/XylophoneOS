# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build Aurora using the same SDK/Qt arguments as build_widgets_fixture.py."""
from pathlib import Path
import os
import subprocess
import sys
import hashlib
import json

root = Path(__file__).resolve().parent
shell = root / 'shell'
subprocess.run([sys.executable, shell / 'prepare_assets.py'], check=True)
command = [sys.executable, root.parent / 'build_widgets_fixture.py',
           '--source', root / 'desktop_shell.cpp', '--resource-qrc', shell / 'shell.qrc']
for name in ('background', 'docker', 'applicationbrowser', 'application_manager', 'filewindow', 'fileworkspace', 'contextmenu', 'settingwindow', 'windowedge', 'status'):
    command += ['--extra-source', shell / (name + '.cpp'), '--moc-header', shell / (name + '.h')]
# File and Setting both commit through the XOS staged replacement API.
client = root.parents[2] / 'user/sdk/file_client.cpp'
if not any(Path(arg).name == client.name for arg in sys.argv[1:]):
    command += ['--extra-source', client]
env = os.environ.copy()
if env.get("XOS_QPA_TRACE") != "1":
    env.setdefault("XOS_QPA_QUIET_FRAMES", "1")
subprocess.run([*command, *sys.argv[1:]], check=True, env=env)
output = Path(sys.argv[sys.argv.index('--output') + 1]).resolve()
receipt_path = output.with_suffix('.receipt.json')
receipt = json.loads(receipt_path.read_text())
receipt['inputs'].update({str(p.resolve()): hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in [Path(__file__), *shell.rglob('*')]
                         if p.is_file() and '__pycache__' not in p.parts})
receipt_path.write_text(json.dumps(receipt, indent=2) + '\n')
