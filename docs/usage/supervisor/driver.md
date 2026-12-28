<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# 在 Xsh 中管理网络与 PCM 驱动

在 PC 的 `xos64>` 输入 `run`，进入 `xsh>`。用 `driver scan` 找到设备，
用 `driver list` 查看驱动状态、构建策略和最近一次完整扫描的候选数量。
`driver show net` 和 `driver show pcm` 会刷新进程状态并检查服务应答。

| 命令 | 用途 |
|---|---|
| `driver scan` | 按 BDF 列出本次引导发现的 PCI 功能、类别、修订和匹配结果 |
| `driver auto` | 为网络和 PCM 分别选择并启动驱动，已有服务继续运行 |
| `driver auto net` / `driver auto net raw` | 自动选择网卡，分别请求网络栈或原始以太网模式 |
| `driver auto pcm` | 自动选择并启动声音输出 |
| `driver list` | 列出网络和声音两个常驻槽，显示内置网络栈、DMA 和已配置的封存实例 |
| `driver start net 41` | 在 00:05.0 启动含 lwIP 的网络服务 |
| `driver start net 41 raw` | 显式选择原始以太网模式，与上一个命令共用一个槽 |
| `driver start pcm 57` | 在 00:07.0 启动 VirtIO 声音输出服务 |
| `driver show net` / `driver show pcm` | 查询本次尝试、最近成功时间、权限、退出状态和上次尝试摘要 |
| `driver stop net` / `driver stop pcm` | 请求服务停止，核对应答并在原期限内收集退出 |

实例号采用十进制的 1 + PCI BDF 编码。上表的 41、57 来自下方 ATA 盘演示。
**默认 Virtio 工作盘与网卡一起使用时，网卡为 57，同时挂载的 PCM 为 41**。
启动盘 49 由 Files 认领。优先用 `driver scan` 核对或用 `driver auto net raw` 启动。
缺少 lwIP 的镜像请求 stack 会报 `stage=stack_unavailable`。在拒绝 DMA 的 ATA
配置下，启动 raw 或 PCM 返回 `stage=policy result=-3`，自动匹配报告 `action=dma_denied`。

网卡还需要独占 IRQ。在 i440fx 演示机中，若同时使用 VirtIO 工作盘，默认的
00:05.0 网卡和 00:06.0 工作盘可能共用 IRQ 10。此时授权返回 `stage=grant result=-5`
（设备忙）。QEMU 启动器会把网卡放在 00:07.0，把轮询式声卡放在 00:05.0，保留工作盘位置。
重启后用 `driver scan` 核对新实例。错误码 -5 也可能来自其他占用，需另查中断路由。

## 如何选择设备

下面是 PC 演示镜像中两条可匹配的记录和清单汇总。

```text
[pci] instance=41 id=1af4:1041 class=020000 match=net bdf=00:05.0 revision=01
[pci] instance=57 id=1af4:1059 class=040100 match=pcm bdf=00:07.0 revision=01
[driver-scan] count=7 net=1 pcm=1
```

清单来自[内核的 PCI 启动快照](../../contracts/device_authorization_v1.md#12-pci-启动清单)。
扫描只读这份快照，设备变化要在下次引导后重新查看。`presence=unknown` 表示管理器
尚未取得完整清单。`presence=boot_snapshot` 表示后面的数字来自最近的完整清单。
`match=none` 表示未匹配，`bootstrap` 表示该实例留给启动存储服务。
`net` 和 `pcm` 是候选，启动时还需要通过授权、驱动初始化和控制查询。

| `driver auto` 的 action | 含义与后续操作 |
|---|---|
| `started` / `active` | 本次启动就绪或已有同模式实例。用 `driver show` 查看最近一次探测 |
| `absent` / `ambiguous` | 无候选或有多个候选。多卡时从 `scan` 选实例并执行 `driver start net <实例号>` |
| `pin_missing` | 存在网卡，但没有安装配置指定的那一张。核对 `stack_instance` 与 BDF |
| `mode_conflict` | 已有另一模式占用网络槽。切换时先 `driver stop net` |
| `stack_unavailable` / `dma_denied` | 缺少网络栈或构建策略拒绝驱动所需的 DMA |
| `unresolved` / `failed` | 上一操作未决或本次启动未能确认就绪。用 `driver show` 查看阶段和结果 |

构建选项 `--driver-autostart` 可选 `off`（默认）、`net`、`pcm`、`net,pcm`、
`raw`、`raw,pcm`。Xsh 在进入首个提示符前按配置匹配一次，持久恢复期间跳过。
已有静态或 DHCP 安装配置仍按指定实例启动网络栈，不能与开机 raw 组合。
手动 `driver auto` 请求两类驱动，网络默认选择 stack。配置为 `raw` 或 `raw,pcm`
时沿用 raw。可用带设备名的命令单独指定模式。

## 读懂状态

- `attempt` 标识本次启动尝试，`pid` 标识当前子进程。终态的 `pid=0`，已收集的
  子进程号见 `last_pid`。同一结果只能被 [wait](wait.md) 或管理器收集一次。
- `starting` 表示启动消息已发送。旧的 `net-start` 和 `pcm-start` 在此时打印 PID。
  `ready` 表示最近一次已认证的控制查询成功，`last_success_ns` 是系统单调时间。
  网络服务可应答和实际能连接目标主机是两项独立检查。
- `failed` 时先看 `stage`。例如 `grant` 的错误码见[设备授权](../../contracts/device_authorization_v1.md)，
  `check` 是对应服务的查询结果。进程结果见 `outcome`、`exit_code` 和可选的 `vector`。
- `uncertain` 表示结果仍待核对。若 `stop_effect=unknown`，使用 `show` 核对子进程，
  管理器会阻止重发。若出现 `cleanup=pending`，继续检查清理记录。收到退出结果后
  仍需由内核决定设备能否再次授予。强制 [kill](kill.md) 后未确认复位可能导致再次授权失败。
- 网络与 PCM 的控制期限分别为 2 秒和 3 秒。列表来自缓存，查询失败不会触发自动重启。

## 进入维护模式

[维护会话](maintenance.md)需要独占工作盘。先执行 `demo quiet` 和 `audio stop` 结束演示任务与 PC Speaker，
再用 `driver list` 查看常驻服务。对运行中的服务分别执行 `driver stop net` 和
`driver stop pcm`，确认正常退出。网络或声音服务仍在运行时，`maint-run` 可能返回
`busy or denied error=-11`。维护结束后用 `maint-status` 确认 `owner=0 worker=0`，
再运行 `driver auto` 恢复所需服务。只需恢复一项时请指定 `net` 或 `pcm`。

## 启动演示和复现 PC 客体检查

从源码根目录运行。需要本地锁定的 lwIP 2.2.1 归档时，将其路径设为
`XOS_LWIP_SOURCE_ARCHIVE`。不提供归档时省略 `--stack`，可验证 raw 和 PCM。
交互演示会创建临时工作盘，同时挂载网卡和声音设备。声音写入临时 WAV，退出时随工作盘清理。

```sh
python3 scripts/build.py --trusted-dma-without-remapping --output-dir build/driver_lab/trusted
python3 scripts/run_driver_demo.py
```

在 `xos64>` 输入 `run`。进入 Xsh 后可依次试用以下命令。

```text
demo quiet
driver scan
driver list
driver auto net raw
driver auto pcm
driver show net
pcm-play 160
driver stop pcm
driver stop net
```

要在进入 Xsh 时自动启动两项服务，设置好 lwIP 归档后执行以下命令。
无 lwIP 时可将开机选项改成 `raw,pcm`。进入 Xsh 后执行 `driver list` 查看结果，
使用 `driver stop net` 停止网卡，再执行 `driver auto net` 按清单重新启动网络栈。
raw 模式对应的重启命令为 `driver auto net raw`。

```sh
python3 scripts/build.py --trusted-dma-without-remapping --driver-autostart net,pcm \
  --output-dir build/driver_m2/accepted/release
python3 scripts/run_driver_demo.py --system build/driver_m2/accepted/release
```

自动检查使用独立的新输出目录。第一条对应含 lwIP 的开机自动匹配镜像，第二条
对应含 lwIP 且以手动模式启动的 `build/driver_lab/trusted`。

```sh
python3 tests/driver_inventory_guest.py --system build/driver_m2/accepted/release \
  --output build/driver_m2/accepted/scan_replay
python3 tests/driver_manager_guest.py --system build/driver_lab/trusted \
  --output build/driver_lab/rounds_replay --stack --rounds 20
```

[设计](../../plans/driver_manager.md) · [M2 记录](../../work_log/8b64dd81_driver_inventory_m2.md) · [M1 记录](../../work_log/249a3b3f_driver_manager_m1_xsh_pcm.md) · [命令索引](../index.md)
