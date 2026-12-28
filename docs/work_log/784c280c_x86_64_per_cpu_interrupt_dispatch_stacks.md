<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 784c280c · x86-64 per-CPU interrupt dispatch stacks

2026-12-27，x86-64 PC BIOS。四核 Mobius 冷启动遇到一次通用保护异常，
错误码 `0x1000`，内核 `cb82d125ababd8df` 的 `0x14fbc1` 对应 `iretq`。
同一启动盘、工作盘和控制器再次进入桌面，用时 441.863 秒。原始串口见
[首次启动](../reports/x86_dispatch_stack_1227/desktop_first.log.gz) 和
[重试](../reports/x86_dispatch_stack_1227/desktop_retry.log.gz)。现有样本无法
唯一归因该异常，也不能估算重现率。

## 栈的归属

原 `interrupt_common` 在被打断线程的内核栈上继续调用 C++。调度器可能让
另一颗 CPU 取得旧线程，而执行调度的 CPU 释放内核门后仍要在旧栈上返回。
在这段时间里，调用链的实际使用期超过了调度器保护的时间。

`src/kernel/arch/x86_64/interrupts.asm` 在通用寄存器和中断现场保存完毕后，
调用 `exceptions.cpp` 的 `interrupt_dispatch_stack`。对来自用户态的普通
入口，用当前 CPU 的 16 KiB 常驻调度栈承载 C++ 调用。原现场留在线程栈，
返回时以调度器选中的帧恢复。嵌套内核入口沿当前调用链向下增长，NMI 和
双重错误保留各自的 IST。使用已有 CPU 记录，无新增用户接口、页或每线程容量。

## 复核

`d6334af8` 上只叠加上述两个生产文件。核对全部 3,216 个系统输入和两个实际
产物。与旧系统相比，`src/boot`、`src/kernel` 和 `src/shared` 内也只有这两个
源文件有变化。宿主为 macOS arm64，GCC 16.2.0、Binutils 2.47.20260726、
NASM 3.02、QEMU 11.1.2。以下使用本机 QEMU，项目工具锁的 11.1.3 需单独核验。

```sh
python3 -B tests/x86_64_dispatch_stack_test.py
python3 -B tests/x86_64_dispatch_stack_test.py --sanitize
python3 -B tests/x86_64_user_return_test.py
python3 -B scripts/build.py --quiet-demos-on-launch
for n in 1 2 4
do
  XOS_QMP_TRANSPORT=pipe python3 -B tests/smp_dispatch_stack_guest.py \
    --system build --cpus "$n" --output "build/stack_$n"
done
```

普通与 ASan/UBSan 分别覆盖四颗 CPU、全部 256 个向量、两种来源和 IST 选择，
用户返回测试通过。客体校验 ISO、内核与构建清单一致，从 ELF 定位各 CPU
记录和实际 `call interrupt_dispatch` 的返回地址。启动比 CPU 数多一个的
`spin`，在 QEMU 暂停时读取常驻栈顶最后一次调用留下的返回地址。采样后
继续执行 `slow`，返回 −7。只读写入测试按预期以 fault 结束。所有 spin 经
kill 和 wait 各回收一次。下列资源按空闲页、进程、完成项的顺序记录。

| 系统 | CPU | 发现返回地址的核 | 栈内非零内容深度（字节） | 初值与终值 |
|---|---:|---|---|---|
| [原系统](../reports/x86_dispatch_stack_1227/before_4.json) | 4 | 12 次均为空 | 448、311、912、912 | 129435 / 2 / 0 |
| [4f7270741907c74d](../reports/x86_dispatch_stack_1227/after_1.json) | 1 | 0 | 1856 | 129436 / 2 / 0 |
| [同一映像](../reports/x86_dispatch_stack_1227/after_2.json) | 2 | 0、1 | 1856、1856 | 129435 / 2 / 0 |
| [同一映像](../reports/x86_dispatch_stack_1227/after_4.json) | 4 | 0、1、2、3 | 1520、1808、1824、1856 | 129435 / 2 / 0 |

旧系统用相同脚本作对照，保留原始 `failed` 回执。三档新系统均在首次采样
看到全部 CPU 的地址。非零内容深度是使用量的下界，不能用来给出最坏栈深。
[回执和完整串口](../reports/x86_dispatch_stack_1227/manifest.json) 中 gzip
解压为原始字节。下一步在双架构共用运行时合流后复跑此测试，并执行四核
Qt 多窗口长负载，分别跟踪调度栈与产品返回结果。
