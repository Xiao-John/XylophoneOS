# MWH 受控换图与 Linux execve

同一份 x86-64 进程程序分别运行在 XOS v10 执行域、XOS v9 执行域与 Ubuntu
5.15.0-25-generic。原生执行域另有专用的换图探针。表中数字是每次开机后通过的
命令或模式数，链接指向原始串口的无损 gzip 副本。

| vCPU | XOS v10 | XOS v9 | Ubuntu | 原生执行域集成 |
| --- | --- | --- | --- | --- |
| 1 | [24](xos_1.log.gz) | [4](compat_1.log.gz) | [14](linux_1.log.gz) | [56](domain_1.log.gz) |
| 4 | [24](xos_4.log.gz) | [4](compat_4.log.gz) | [14](linux_4.log.gz) | [56](domain_4.log.gz) |

[输入](inputs.json)给出两套系统的源码基线和覆盖路径、产物、实际 QEMU 版本、
SDK、Linux 运行库、控制程序和构建回执的摘要。工具链声明中的 QEMU 版本取自
构建配置，实际运行版本取自 `common.qemu`。`runs` 按 vCPU 数记录工作盘在两次
启动前的各自摘要。v9 接着使用 v10 跑过的盘。两边使用同一份新代理和 Linux ELF。

[结果](results.json)列出命令、等待、代次、拒绝结果和资源回收。资源三列依次是空闲
页、任务数、完成记录数。`rejected_edited_traces` 是对串口副本的离线拒绝计数。
参见[原生工作记录](../../work_log/5a840b32_mwh_controlled_images.md)与
[Linux 工作记录](../../work_log/0395c896_mwh_linux_execve.md)中的构建、实测范围及复跑方法。

## 重放公开串口

在收录本次实现的仓库根执行。先单独核验本目录的清单，再核对两档 CPU 数、启动
身份、命令顺序、每次回收及换图事件。Ubuntu 还核对客体内程序、运行库和输入的摘要。

```sh
python3 -B - <<'PY'
import gzip, json, re, shutil, sys, tempfile
from pathlib import Path
sys.path.insert(0, 'tests')
from report_manifest_check import check_reports
from mwh_execution_domain_guest import image_modes, verify_images
from mwh_linux_process_guest import modes, verify_case
from mwh_process_linux_control import check_log, modes as common
root = Path('docs/reports/mwh_linux_execve_1228')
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
    for kind in ('domain', 'xos', 'compat'):
        text = serial(kind)
        built = inputs['compatibility' if kind == 'compat' else 'xos']['build_id'].encode()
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
                assert b'[task] event=reclaimed pid=49 pages=93' in block
                seen.add(cmd)
        assert seen == extra.keys()
        if kind == 'domain':
            assert len(blocks) == 56
            assert b'kind=killed' in blocks[-1] and b'MWH_WRITE_RETURN_OK' not in blocks[-1]
            images = []
            for block in blocks[:-1]:
                status = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', block)
                assert b'F11_DOMAIN_PASS' in block and b'F11_FAIL' not in block and b'kind=exited code=0' in status
                name = block.splitlines()[0].decode().removeprefix('exec-driver /bin/domain_probe ')
                if name and name.split()[-1] in image_modes:
                    images.append(verify_images(block, name))
            assert images == run[kind]['images'] and len(images) == len(image_modes)
            continue
        ordered = modes if kind == 'xos' else ('true', 'glibc', 'exec_old', 'true')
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
