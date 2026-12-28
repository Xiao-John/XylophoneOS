# a78d35c2 · XEW 控制台交接后的副核输出

2026-12-28。副核可能在 Xsh 已经取得终端后才拿到首个线程。
`tasks_enter_cpu` 原先此时逐项打印 CPU 和 PID，导致控制记录插入用户输入或命令输出。
使用用户控制台的运行时在交接前仍记录在线核数，交接后停止写该条副核诊断。
调试串口配置保留原跟踪。调度、任务归属和并行执行路径沿用原实现。

在 Apple Silicon macOS 上，使用安装器展开后的实际 CLI 和独立临时实例，
配置 10 核、1 GiB，接入伪终端并连续执行 12 次 `exec-file /xew/hello`。
构建 `fbb3dcaa1f6b6b44` 触发 “CPU diagnostics in Xsh”。
修复后构建 `c14c07eb757a1f32` 的原始终端通过，命令、标准输入、导入、同步关机和冷读回通过。
`xew_smp.py` 的 1/2/4 核工作负载及回收通过，四核实测用户 CPU 时间与宿主墙钟时间之比为 2.64。
内存回收测试也直接读取原始输出。

```sh
make package_xew_pkg
python3 tests/xew_installer_smoke.py build/XEW-1.0.0-arm64.pkg
python3 tests/xew_smp.py --output build/xew_smp_100 --cpus 1 2 4
```
