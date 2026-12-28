# MWH 受控进程页视图与 glibc posix_spawn

同一份 x86-64 Linux 程序在 XOS v11、v10、v9 执行域和 Ubuntu 5.15.0-25-generic
下运行。原生执行域集成另用受控汇编程序。表内数字为每次开机后通过的命令或
模式数，链接指向原始串口的无损 gzip 副本。

| vCPU | XOS v11 | XOS v10 | XOS v9 | Ubuntu | 原生执行域集成 |
| --- | --- | --- | --- | --- | --- |
| 1 | [30](xos_1.log.gz) | [5](compat_images_1.log.gz) | [5](compat_1.log.gz) | [18](linux_1.log.gz) | [68](domain_1.log.gz) |
| 4 | [30](xos_4.log.gz) | [5](compat_images_4.log.gz) | [5](compat_4.log.gz) | [18](linux_4.log.gz) | [68](domain_4.log.gz) |

四核原生集成中，已有 live_vm 组的 83 次更新有一次在拒绝后安全恢复并重试成功。
同一内核、SDK 和 ELF 的[四核严格复跑](strict_4.log.gz)为 4/4，83 次均首次通过。
两次运行分别保留在四核结果的 `domain` 与 `strict` 中。

[输入](inputs.json)记录各系统冻结源码、工具、SDK、运行库、构建回执及工作盘
摘要，另列 ARM 交叉构建的源码和产物。实际 QEMU 版本见 `common.qemu`。
各档均使用同一份新代理和 Linux ELF，工作盘按 v11、v9、v10 的顺序复用，
每次启动前单独核对。Ubuntu 在客体内核对对应文件摘要。

[结果](results.json)列出每条命令、助手创建、父恢复、等待、换图、撤销边界和
回收。资源三列依次是空闲页、任务和完成记录。`rejected_edited_traces` 表示
在离线副本上刻意删除、重复或篡改事件后被重放检查拒绝的份数。
参见[原生工作记录](../../work_log/95e9d096_mwh_controlled_process_views.md)与
[Linux 工作记录](../../work_log/18682eff_mwh_linux_glibc_posix_spawn.md)。


## 重放公开串口

在收录本次实现的仓库根执行。先单独核验本目录的清单，再核对两档 CPU 数、启动
身份、命令顺序、每次回收及换图事件。Ubuntu 还核对客体内程序、运行库和输入的摘要。

```sh
python3 -B - <<'PY'
import gzip, json, re, shutil, sys, tempfile
from pathlib import Path
sys.path.insert(0, 'tests')
from report_manifest_check import check_reports
from mwh_execution_domain_guest import image_modes, verify_images, view_modes, verify_views, verify_all_views
from mwh_execution_domain_guest import live_vm_trace, verify_live_vm
from mwh_linux_process_guest import modes, verify_case
from mwh_process_linux_control import check_log, modes as common
root = Path('docs/reports/mwh_linux_spawn_1228')
with tempfile.TemporaryDirectory() as tmp:
    shutil.copytree(root, Path(tmp) / root.name)
    listing = check_reports(Path(tmp))
    assert listing['status'] == 'passed' and listing['compliant'] == [root.name]
inputs = json.loads((root / 'inputs.json').read_bytes())
runs = json.loads((root / 'results.json').read_bytes())
files = inputs['common']['ubuntu']['files']
assert files['bin/process_probe'] == inputs['common']['process_probe_sha256']
for cpu in (1, 4):
    run = runs[str(cpu)]
    def serial(kind):
        return gzip.decompress((root / f'{kind}_{cpu}.log.gz').read_bytes())
    groups = ['domain', 'xos', 'compat', 'compat_images']
    if cpu == 4:
        groups.append('strict')
    for kind in groups:
        text = serial(kind)
        source = {'compat': 'compatibility', 'compat_images': 'compat_images'}.get(kind, 'xos')
        built = inputs[source]['build_id'].encode()
        assert re.findall(rb'(?m)^\[boot\] event=kernel_enter arch=x86_64 build=([a-f0-9]+)\r?$', text) == [built]
        assert re.findall(rb'(?m)^\[smp\] event=runtime online=(\d+) ', text) == [str(cpu).encode()]
        rows = re.findall(rb'(?m)^\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)\r?$', text)
        base = run[kind]['baseline']
        checks = run[kind]['checks']
        extra = run[kind].get('resource_rechecks', {})
        assert list(map(int, rows[0])) == base
        assert len(rows) == 1 + len(checks) + sum(len(v) - 1 for v in extra.values())
        seen = set()
        blocks = re.split(rb'(?m)^xsh> (?=exec-)', text)[1:]
        for block, case in zip(blocks, checks, strict=True):
            cmd = case.get('command', case.get('entry'))
            assert block.splitlines()[0].rstrip() == cmd.encode().rstrip()
            assert case['status'].startswith('passed') and case.get('after', base) == base
            values = re.findall(rb'(?m)^\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)\r?$', block)
            samples = [list(map(int, row)) for row in values]
            assert samples == extra.get(cmd, [base]) and samples[-1] == base
            if cmd in extra:
                assert re.search(rb'\[task\] event=reclaimed pid=\d+ pages=\d+', block)
                seen.add(cmd)
        assert seen == extra.keys()
        if kind in ('domain', 'strict'):
            updates = []
            for block, case in zip(blocks, checks, strict=True):
                name = case['command'].removeprefix('exec-driver /bin/domain_probe ')
                if not name.startswith('/bin/live_vm '):
                    continue
                assert b'F11_DOMAIN_PASS' in block and b'F11_FAIL' not in block and b'kind=exited code=0' in block
                row, events = live_vm_trace(block, name)
                verify_live_vm(block, row, events, cpu)
                row['status'] = 'passed_after_recovery' if row['recovered_passes'] else 'passed_first_attempt'
                assert row['status'] == case['status']
                updates.append(row)
            assert len(updates) == 4 and updates == run[kind]['live_vm_page_updates']
            assert sum(row['total'] for row in updates) == 83
            failures = [failure for row in updates for failure in row['first_attempt_failures']]
            assert failures == ([[30, 9, 3, 0, 826366255, -7]] if cpu == 4 and kind == 'domain' else [])
            if kind == 'strict':
                assert len(blocks) == 4 and run[kind]['strict_page_updates']
                assert not any(row['tlb_wait_failed'] for row in updates)
                continue
        if kind == 'domain':
            assert len(blocks) == 68
            assert b'kind=killed' in blocks[-1] and b'MWH_WRITE_RETURN_OK' not in blocks[-1]
            images = []
            views = []
            retired = []
            for block in blocks[:-1]:
                status = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', block)
                assert b'F11_DOMAIN_PASS' in block and b'F11_FAIL' not in block and b'kind=exited code=0' in status
                name = block.splitlines()[0].decode().removeprefix('exec-driver /bin/domain_probe ')
                if name and name.split()[-1] in image_modes:
                    images.append(verify_images(block, name))
                if name and name.split()[-1] in view_modes:
                    value = verify_views(block, name)
                    views.append(value)
                    if 'view_retry' in name:
                        first, last = value['parent'], value['child']
                        rows = re.findall(rb'\[task\] event=reclaimed pid=(\d+) pages=(\d+)', block)
                        entries = sorted((int(pid), int(n)) for pid, n in rows if first < int(pid) < last)
                        assert [pid for pid, _ in entries] == list(range(first + 1, last))
                        for batch, (pid, pages) in zip(value['aborted_batches'], entries, strict=True):
                            retired.append([batch, pid, pages])
            assert images == run[kind]['images'] and len(images) == len(image_modes)
            assert views == run[kind]['views']
            assert verify_all_views(views) == run[kind]['view_cancelled_batches']
            assert sorted(retired) == run[kind]['staged_reclaims']
            continue
        old_exec = 'exec_old' if kind == 'compat' else 'exec_shared'
        ordered = modes if kind == 'xos' else ('true', 'glibc', old_exec, 'spawn_old', 'true')
        for mode, block, case in zip(ordered, blocks, checks, strict=True):
            entry = '/bin/true' if mode == 'true' else '/bin/process_probe ' + mode
            assert case['entry'] == 'exec-driver /bin/mwh ' + entry
            observed = {}
            verify_case(mode, block, observed)
            assert all(case[k] == v for k, v in json.loads(json.dumps(observed)).items())
        if kind == 'xos':
            assert any(-1 in row['parked'] for row in checks)
    check_log(serial('linux').decode(), cpu, files)
    assert run['linux'] == dict.fromkeys(common, 0)
    print(cpu, 'vCPU verified')
PY
```
