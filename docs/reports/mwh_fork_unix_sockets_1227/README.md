# MWH 父子进程继承 UNIX 套接字

每个 CPU 档位分别启动 XOS 和 Ubuntu 5.15.0-25-generic，两边执行相同的 x86-64
动态 ELF。三个新增共同场景覆盖流式双向收发、分组和半关闭、带描述符的消息。
XOS 另测 2 KiB 满队列与执行域绑定限制。

| vCPU | XOS | Ubuntu |
| --- | --- | --- |
| 1 | [18 条命令](xos_1.txt) | [10 个共同模式](linux_1.txt) |
| 4 | [18 条命令](xos_4.txt) | [10 个共同模式](linux_4.txt) |

[输入清单](inputs.json)记录系统、工具、程序、外部运行库、原始构建回执和源码差异。
[逐项结果](results.json)中，socket_waits 的三列依次是等待类别、Linux TID 和
停驻的系统调用号，资源三列是空闲页、任务和完成记录数。四个文本均为原始串口
的派生副本，统一为 LF、去除行尾空白并补末尾换行。原始回执和串口摘要、重建命令
及覆盖边界见[工作记录](../../work_log/77391719_mwh_fork_unix_sockets.md)。

## 从仓库根重放公开记录

在收录本报告的提交中运行以下命令。先用平铺清单核验文件，再从串口独立提取
运行命令、父子进程、等待与回收结果。
完整系统重跑另需工作记录中列出的工具链和已锁定的 Ubuntu 输入。

```sh
python3 -B - <<'PY'
import hashlib, json, re, sys
from pathlib import Path
sys.path.insert(0, 'tests')
from report_manifest_check import check_reports
from mwh_linux_process_guest import modes, verify_case
from mwh_process_linux_control import check_log, modes as common
root = Path('docs/reports/mwh_fork_unix_sockets_1227')
assert root.name in check_reports(root.parent)['compliant']
inputs = json.loads((root / 'inputs.json').read_text())
results = json.loads((root / 'results.json').read_text())
for path, digest in inputs['overlay_sha256'].items():
    assert hashlib.sha256(Path(path).read_bytes()).hexdigest() == digest, path
files = inputs['control']['files']
assert inputs['probe_sha256'] == files['bin/process_probe']
for name in ('lib64/ld-linux-x86-64.so.2', 'lib/x86_64-linux-gnu/libc.so.6'):
    assert inputs['runtime']['/mwh/rootfs/' + name] == files[name]
for n in (1, 4):
    run = results[str(n)]
    text = (root / f'xos_{n}.txt').read_bytes()
    assert re.findall(rb'^\[smp\] event=runtime online=(\d+) ', text, re.M) == [str(n).encode()]
    assert ('build=' + inputs['system']['build_id']).encode() in text
    resources = re.findall(rb'^\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)$', text, re.M)
    assert [list(map(int, v)) for v in resources] == [run['baseline']] * (len(modes) + 1)
    blocks = re.split(rb'^xsh> exec-driver /bin/mwh ', text, flags=re.M)[1:]
    for mode, block, case in zip(modes, blocks, run['xos'], strict=True):
        entry = '/bin/true' if mode == 'true' else '/bin/process_probe ' + mode
        assert case['entry'] == 'exec-driver /bin/mwh ' + entry and block.splitlines()[0] == entry.encode()
        assert case['status'] == 'passed' and case['after'] == run['baseline']
        observed = {}
        verify_case(mode, block, observed)
        assert all(case[k] == v for k, v in json.loads(json.dumps(observed)).items())
    assert any(-1 in case['parked'] for case in run['xos'])
    linux = (root / f'linux_{n}.txt').read_text()
    check_log(linux, n, files)
    assert run['linux'] == {mode: 0 for mode in common}
    print(n, 'vCPU', len(blocks), 'XOS commands and', len(common), 'Ubuntu cases passed')
PY
```
