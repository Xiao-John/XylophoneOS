<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW command latency

2026-12-28，`codex/xew_command_latency`，起点 `4307d37e`。
[实测与原始样本](../reports/xew_latency/README.md) ·
[测量脚本](../../tests/xew_latency.py) · [接口](../contracts/apple_virtualization.md)

## 问题与改动

在单核 Apple VZ 上，初测一条 60 KiB 的 `exec -i cat` 往返需要约半秒。
三条 4096 字节管道、Virtio socket 分段发送和设备完成等待都会在一次未就绪后
睡眠一个 10 ms 时钟周期。小请求也可能反复遇到同一开销。

- `xew_execution.cpp` 保持非阻塞轮转。启动子进程或传输字节后，允许最多四次
  `yield` 给可运行的进程，随后恢复原有休眠。每轮检查 30 秒期限。
- `virtio_socket.cpp` 为每次发送和有期限的接收提供八次让出机会。
  无限期等待首包时直接使用原有休眠。保留设备事件检查、信用额度和描述符所有权。
- `virtio_console.cpp` 在收发取得进展后允许四次让出。空闲时仍按时钟周期休眠。
- `scripts/aarch64_users.py` 只对 Apple VZ 的 Virtio 块设备请求开启八次复查。
  每次均检查授权、状态、几何和期限。请求仅提交一次，完成验证、复位、Files 同步
  和停机回执沿用原有约束。代价是活动期间多做少量系统调用和 MMIO 读取。

## 回归

`make smoke_xew` 重新生成客体 `63f12c39c0172ca3`、签名宿主和独立包。
通过 4 组宿主、6 项 SDK、36 组 Apple 实机及 8 组独立包检查，
包括满帧、提前关闭、超时恢复、空闲唤醒、终端交还和冷启动读回。
Swift 链接过程中仍有两条本机 CommandLineTools 搜索路径警告。
本轮执行 Apple VZ 和宿主设备模型，PC 和 QEMU 资格沿用各自已有记录。

```sh
python3 tests/virtio_block_host.py --sanitize --output build/xew_perf/block
python3 tests/virtio_block_host.py --sanitize --apple-vz --output build/xew_perf/block_vz
```

模型在读取完成环之后模拟延迟完成，验证用尽预算后只睡一次，
下一请求重新获得预算，并覆盖停滞、复位失败和不重放。
首轮模型进程成功退出，但 UBSan 在 stderr 指出夹具先对指针加物理地址再减基址，
中间值越界。修正为先算偏移，并让未定义行为直接终止测试。
重跑两种配置各五个场景均通过，stderr 为空。

## 后续

用相同脚本区分宿主进程启动、常驻请求和终端延迟。进一步评估空闲 CPU、
活动功耗及多路就绪通知时，应同时保留当前的停滞、取消、输出背压和同步检查。
