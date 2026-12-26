# SPDX-License-Identifier: LicenseRef-MITNC-1.0
from pathlib import Path
from contextlib import closing
import json,sys,tempfile
sys.path[:0]=['tests','scripts']
from native_tls_guest import Guest,boot,command,create_fat32,transfer,sha
from xypm_format import load_json,verify_package
p=Path('build/mitnc_migration');out=p/'hello_release_guest';out.mkdir(exist_ok=False)
profile=load_json(p/'glibc_kit_release/profile.json');pkg=verify_package(p/'hello_release.xpk',profile);installer=Path('build/vim_release_installer3/xypm.elf');report={'status':'failed','system_source_commit':'aaf700bfda6e78da2897bf52701b0c74c426f571','system_sha256':sha(p/'system_release/xos-install.iso'),'package_sha256':pkg['sha256'],'installer_sha256':sha(installer),'installer_scope':'existing pre-migration test installer','checks':[]}
try:
 with tempfile.TemporaryDirectory(prefix='xos-mitnc-hello-') as tmp:
  disk=Path(tmp)/'work.img';create_fat32(disk,512)
  for folder in ['/usr','/usr/bin']:transfer(disk,'mkdir',folder)
  transfer(disk,'import','/usr/bin/xypm',installer);transfer(disk,'import','/hello.xpk',p/'hello_release.xpk')
  with closing(Guest(p/'system_release/xos-install.iso','mitnc_hello_install',work_disk=disk,log_dir=out)) as guest:
   boot(guest);command(guest,'audio stop',b'xsh> ');row=command(guest,'maint-run /usr/bin/xypm install /hello.xpk --sha256 '+pkg['sha256'],b'xsh> ',timeout=300)
   (out/'install.log').write_bytes(row);assert b'maintenance: completed' in row and b'committed transaction cleaned' in row;report['checks'].append('new_mitnc_package_install_and_cleanup')
   row=command(guest,'exec-file /usr/bin/mitnc_hello',b'kind=exited code=',timeout=90);assert b'Hello from XOS package: xos.mitnc_hello' in row and b'kind=exited code=0' in row;report['checks'].append('sdk_built_application_runs');command(guest,'sync',b'[files] sync=ok')
  with closing(Guest(p/'system_release/xos-install.iso','mitnc_hello_cold',work_disk=disk,log_dir=out)) as guest:
   boot(guest);row=command(guest,'exec-file /usr/bin/mitnc_hello',b'kind=exited code=',timeout=90);assert b'Hello from XOS package: xos.mitnc_hello' in row and b'kind=exited code=0' in row;report['checks'].append('cold_boot_application_runs')
   row=command(guest,'exec-file /usr/bin/xypm info xos.mitnc_hello',b'kind=exited code=',timeout=90);assert pkg['sha256'].encode() in row and b'kind=exited code=0' in row;report['checks'].append('cold_boot_database_identity')
   transfer_dest=out/'installed_license';command(guest,'sync',b'[files] sync=ok')
  transfer(disk,'export','/usr/share/licenses/xos.mitnc_hello/LICENSE',transfer_dest);assert transfer_dest.read_bytes()==Path('LICENSE').read_bytes();report['checks'].append('installed_mitnc_text_exact_readback')
 report['status']='passed_subset'
finally:
 (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report,indent=2))
