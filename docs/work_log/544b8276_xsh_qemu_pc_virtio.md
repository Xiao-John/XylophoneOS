<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# 544b8276 · Xsh 驱动管理合流与 QEMU PC 默认 Virtio 工作盘

2026-12-28。接续 [M2](8b64dd81_driver_inventory_m2.md) 与
[桌面首屏](3dccd6d4_mu7_tcg_files.md)。实现定格 `e7a84e77`，在
macOS arm64、Python 3.12、x86_64-elf GCC 16.2.0、NASM 3.02 和 QEMU 11.1.3 上验收。
[计时与资源记录](../reports/pc_virtio_1228/results.json)绑定了 3,468 个源输入和
365 个产物，逐项复核摘要。

## 合流决定

- 保留 XEW 的 sys112 op13–15，把未合流的 PCI 启动清单登记到 op16，共享头、
  SDK、清单、内核与客体探针同步。保留 Xsh 一次输出启动前缀和 PID，子进程由管理器收集一次。
- Make 的普通 PC 目标、候选构建默认选 `--qemu-work-disk virtio`。Files 独占
  00:06.0。底层无参数构建和双架构独立救援配方保留原策略。
  `run_qemu.py`、解压包 `launch.py` 与图形及 Files 测试依据清单选盘。
  清单支持 ATA 旧包。候选装配核对系统和安装器的存储配置。
- i440fx 的 05.0 和 06.0 会共用 IRQ 10。普通 Virtio 盘同时挂网卡时把 NIC
  放在 07.0，PCM 轮询设备放在 05.0。共享 IRQ 负例仍要求内核拒绝网卡授权。

## 实测

在独立源码目录执行以下命令。安装与 smoke 复用同一组内核及 SDK。
第二种盘的构建另用干净目录。

```sh
make install-iso
make -o build smoke
python3 -B tests/driver_manager_guest.py --system build --output build/control
make install-iso WORK_DISK_BACKEND=ata
```

- 普通系统 `64bebee58d0f5e3d` 通过 BIOS 至运行时 10 组 79 项及 22 项许可材料检查。
  先前宿主默认 11.1.2 在内核用例因版本不匹配退出，随后使用
  [已锁定的模拟器](f8063f9d_primary_bios_runtime_and_pinned_qemu_regression.md)重跑。
  驱动管理 10 项通过，含 ARP、播放、双服务两轮回收、异常退出和拒绝再授予。
  启用 `--driver-autostart raw,pcm --quiet-demos-on-launch` 的 `6902b19ba59e1960` 通过
  `tests/driver_inventory_guest.py --raw` 的双设备正例与共享 IRQ 反例。
  合流初测的 ATA 系统 `f19f830da7e0d4f9` 通过清单和默认 DMA 拒绝。
- 临时解压目录仅放安装 ISO、安装清单、独立启动器和新工作盘。直接使用启动器生成的
  QEMU 命令，普通 Virtio、ATA `5fa1040ad96c3434` 与同一 ATA 安装器移除新增清单字段
  三次均安装 Dash，进入交互模式、执行 echo、退出并同步。旧格式用例使用当前构建的 ATA ISO。
- 复用前轮三个 Qt XPK 与同一工作盘，以 `tests/mobius_mu7_startup_guest.py`
  省略后端选项，单核 TCG 分别执行 `--rounds 3 --desktop-only` 和 `--rounds 1`。
  会话命令至桌面扫描输出 4.627、4.614、4.613 秒，完整交互 4.627 秒。
  后者打开 Demo、Notes，输入后关闭和重开，再输入并注销。四次停服均恢复
  `[129333, 2, 0]` 和空 IPC 池。计时起点在 Xsh 发出会话命令。
- 驱动状态、控制探测、管理器、清单、PCI 观察、Virtio 块和声音模拟均通过。
  `ipc_device_host.py` 使用 Linux memfd，Darwin 无此接口，交由 Linux 组合回归。

## 发行准备

- 合流后的 lwIP 2.2.1 系统 `31073b138aeb8b12` 使用默认工作盘。以锁定归档设置
  `XOS_LWIP_SOURCE_ARCHIVE`，执行 `make build`、`scripts/build_net_lifecycle_probe.py`
  和 `tests/net_service_guest.py --serial-only`，14 项检查与 12 轮撤销通过。
  XEW 的单核、四核并行探针也通过。
- 用 `scripts/package_glibc_sdk.py` 暂存同一 Qt 应用 kit，配合锁定 sbase
  `c546c3a5` 运行 `scripts/release_pipeline.sh build`。初次在 stock 阶段发现
  Files 新增依赖的两个 IPC 头未随 xypm 暂存。补齐后五个单元链接成功，
  生成 46 个成员的 XPK。补充头文件依赖测试，子构建诊断保留在发行日志。

- `tests/glibc_release_pipeline_host.py` 原先在 Darwin 两项失败。按平台选择
  `renameatx_np(RENAME_EXCL)` 后 20 项通过，1 项因宿主未挂载预发布 SDK 跳过。
  已覆盖并发创建空目录、缺少原子操作时的拒绝和冻结后校验。
- 12 个旧报告目录的 19 条报错均来自清单结构。核对所有 144 个成员、原始摘要、
  可用长度和目录集合后，只把根清单转换为契约格式。P1-D 的历史引用仍对应冻结父提交
  `03462213`。`tests/report_manifest_check.py` 通过，494 个平铺目录和 62 个历史目录分列。
- [下一版准备](../releases/next_release.md)列出版本与实际选包。当前开放登记为
  `vim_runtime_ncurses_release_review`。下一步按新版本和最终软件清单运行
  [glibc 全套流程](../releases/glibc_pipeline.md)，本次未组装完整公开发行归档。
