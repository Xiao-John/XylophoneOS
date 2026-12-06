# F24–F27：原生运行时、统一等待与分页存储组合

日期：2026-12-06。作者：Codex。本记录只汇总已分别发布的模块和一次最终组合运行，
不修改全局 `state.md`，不把窄场景资格写成全部里程碑完成。

## 可复核的组合基线

公开依赖分支：`codex/f24-f27-integrated-base`。

- Commit：`9cb9300afdb07e544369a576f3f0c030f366fda7`。
- Tree：`a2cbc392cb1ed952c2b03d20d9a5023de53906b3`。
- Parents：`e7eb6d6424b279dc43cd0581257edc8596c6efc3`、
  `8ea29dc1bccf76d35c6e486afbf8bcf237b41dca`、
  `07bc3173aeaff14c8310c8560b8527922086e563`。

三个 parent 分别带入已经合成的运行时／等待／存储依赖、设备退休修复与应用卷恢复。
所有功能保留各自的提交历史；SDK 登记与构建选项合并后形成上面的唯一 tree。
最终构建工作区使用本地 merge commit
`dfedf69bd376d8b9f8b5041bc307e20b3032b230`，其 tree 与公开 commit 完全相同。
该本地 merge 的中间 parent 只是合成顺序不同，不是另一份实现。

| 模块 | 已交付的行为 | 独立 PR |
| --- | --- | --- |
| F24 | BIOS 归一化拓扑、真实 AP 启动、按 CPU 调度／唤醒、TLB 退休与 VM／grant 失败保留 | [#585](https://github.com/Xiao-John/XylophoneOS/pull/585)、[#592](https://github.com/Xiao-John/XylophoneOS/pull/592)、[#594](https://github.com/Xiao-John/XylophoneOS/pull/594)、[#598](https://github.com/Xiao-John/XylophoneOS/pull/598)、[#600](https://github.com/Xiao-John/XylophoneOS/pull/600) |
| F25 | 混合等待、notification、设备与 FD 适配、UART worker、终端 FD 可读事件 | [#559](https://github.com/Xiao-John/XylophoneOS/pull/559)、[#571](https://github.com/Xiao-John/XylophoneOS/pull/571)、[#581](https://github.com/Xiao-John/XylophoneOS/pull/581)、[#589](https://github.com/Xiao-John/XylophoneOS/pull/589)、[#591](https://github.com/Xiao-John/XylophoneOS/pull/591)、[#595](https://github.com/Xiao-John/XylophoneOS/pull/595) |
| F26 | 应用卷事务、持久对象与权限、保留／回收、Files／SDK 接入、磁盘 COW 页树 | [#562](https://github.com/Xiao-John/XylophoneOS/pull/562)、[#568](https://github.com/Xiao-John/XylophoneOS/pull/568)、[#580](https://github.com/Xiao-John/XylophoneOS/pull/580)、[#597](https://github.com/Xiao-John/XylophoneOS/pull/597)、[#599](https://github.com/Xiao-John/XylophoneOS/pull/599) |
| F27 | Virtio 4KiB 几何、队列／flush 观察、显式恢复、原生 NVMe、VT-d 默认拒绝与 DMA 隔离 | [#560](https://github.com/Xiao-John/XylophoneOS/pull/560)、[#572](https://github.com/Xiao-John/XylophoneOS/pull/572)、[#582](https://github.com/Xiao-John/XylophoneOS/pull/582)、[#587](https://github.com/Xiao-John/XylophoneOS/pull/587)、[#596](https://github.com/Xiao-John/XylophoneOS/pull/596) |
| F24/F27 | 设备隔离期间保留进程／CR3／预算身份，exec 在设备授权未退休时提前返回 busy | [#602](https://github.com/Xiao-John/XylophoneOS/pull/602) |
| F26/F27 | 恢复所有实际配置的消费者、损坏转离线、整盘 4Kn 应用卷、离线工具分页接入 | [#603](https://github.com/Xiao-John/XylophoneOS/pull/603) |

## 组合验证的范围

沿用预发布完整 SDK `xos-sdk-glibc-preview-3`：GCC 16.2.0、Binutils
2.47.20260726、NASM 3.02、QEMU 11.1.3。归档 SHA-256 为
`d3a4dd424fe33215df1d5ef9f93415b634799d52b4126d07dbe08f1fb59b1dcb`，
此前已核对官方 checksum。构建使用仓库既有运行库配置；没有混用 glibc 与 newlib
的头、对象或启动代码。

最后组合只执行下列一次完整构建和一次 4 CPU 用例，复用 #603 的输入和断言：

```sh
python3 scripts/build.py --output-dir build/f24_f27_integrated \
  --nvme-block-instance 49 --dma-remapping-required \
  --application-volume-start 0 --application-volume-blocks 4096
python3 tests/application_nvme_4k_guest.py \
  --system build/f24_f27_integrated \
  --output ../build_f24_f27_integrated/guest --cpus 4
```

Q35、TCG、4 个逻辑 CPU、NVMe namespace 1、4096 字节逻辑块、required Intel
VT-d、16MiB 整盘应用卷，FAT 不挂载。种子是实际落盘的 256KiB 文件；用例读取
尾部、跨页覆盖、在超过 4GiB 的偏移写入、同步、拒绝健康消费者上的恢复请求，
退出后完整导出并逐字节比较原文件范围和稀疏写入区域。该用例不注入设备故障。

完整构建与唯一客体均 exit 0。Build ID 为 `c5678a17bac249bc`，source SHA-256 为
`c5678a17bac249bce24fc3694e7de5680d93932b809cf236fcc6bf7e7e928273`，
kernel 为 1,454,096 字节。串口记录 `runtime online=4`，CPU 1／2／3 分别进入
PID 2／3／4 的用户执行；不只是向 QEMU 传了 `-smp 4`。

```text
PASS vtd_4kn_native_mount_and_read_real_256kib_file
PASS real_4kn_cross_page_write_sparse64_and_flush
PASS healthy_application_only_recovery_busy_preserves_consumer
PASS actual_nvme_geometry_flush_counters_and_absent_fat
PASS offline_exact_256kib_preservation_and_sparse_readback
APPLICATION_NVME_4K_GUEST_PASS
```

实际成功完成 6 次 flush；对象 ID 仍为 1、内容代次增至 4，文件逻辑长度为
4,294,971,400 字节。完整 256KiB 数据和稀疏尾部逐字节一致。没有非预期 fault
或 panic；既有启动隔离探针 PID 5 的 vector 14、RIP `0x40000060`、CR2
`0x100000` 按预期被终止，runner 按完整身份核验，没有把任意 fault 忽略掉。
本 profile 没有 FAT，监督管理因此保留 FAT 的 `startup locked` 维护门；本次
使用已明确放行的 `app-files`、`files-recover` 等管理入口，不声称 FAT 启动恢复
或任意外部应用启动通过。

| 产物 | SHA-256 |
| --- | --- |
| System `manifest.json` | `379c4fc375b59fd1f862dc72be52d8e0843342f951972905f49ecef10db6163f` |
| `xos-install.iso` | `7a545825d42b1bcbbb0d320f1b869a5643e0715885ef1d7b4043833acf61810c` |
| `kernel.bin` | `faa85a9a4748db215f7639a6cc5e4f464d9a75e5fc4cd1043f91b0b3bcef1948` |
| Guest `report.json` | `260ee9d55bce3bb61988cab3e478d637946094edb1a72b85981b41eaf0ac49ce` |
| Guest `manifest.json` | `29665c1e22176ea75faee3b6764c23630b9300c6b70fccb341b48667a8ad4254` |
| Serial log | `6c73b9ccf707d553fd777652c4065fc22632fdcb252719f0e542673eafc2f231` |
| 完整 256KiB 读回 | `067cce62be9c9183aa5d1efc378b19e10eae9993b793368c115ca0fe3e891a66` |
| 稀疏尾部读回 | `3a44a30cdf93e54a5c249c10e0c063b4222cd058cae9d608c237aa28494a3bcf` |
| 客体执行后卷镜像 | `a9ac011a779e09f4b3bab952589ea103d88e481593dd9143e9945f02c07d7820` |

系统产物位于 `build/f24_f27_integrated`，运行报告位于
`../build_f24_f27_integrated/guest`。发布前用 `scripts/verify_evidence_index.py`
核对客体平铺 manifest（6/6）以及系统 manifest 的 artifacts 字段（342/342），
全部匹配。本记录只增加文档，受构建绑定的 `src/scripts/tests/config` 没有变化。

## 证据边界与保留限制

每个模块的宿主、sanitizer、严格对象或客体证据仍以自己的编号 work_log 为准；
它们不因合并而自动成为最终 tree 的全套回归资格。尤其 F25 glibc FD 适配的生产
宿主用例与编译检查不冒称为本次原生镜像中的 glibc FD 客体运行。

- SMP 首档最多 4 CPU，不同进程可以并行；同一进程的线程由一个 CPU 执行，内核
  共享变更仍经过全局入口门。完整 F24 Gate B/C 混跑、尾延迟、入口持有 CPU 失效
  隔离和同一地址空间多 CPU 并行没有在本组完成或宣称通过。
- 应用卷当前为 32 个对象、平坦命名空间，物理数据／索引池最多 256MiB；64 位稀疏
  偏移不等于无限物理容量。旧 catalog v1/v2 按契约只读导出，不静默转换或格式化。
- 必须通过设备停止、CPU 映射撤销与 IOTLB 退休证明才能回收 DMA；无法证明时仍
  隔离保留。exec 需要先成功关闭或撤销设备授权，时间过去本身不是退休证明。
- F27 的 required VT-d profile 仍限已实现的单 DRHD、segment 0、已验证根总线
  endpoint 范围；不声称通用 PCI 桥拓扑、物理硬件或热插拔资格。4Kn FAT 未实现。
- #603 的旧轮 3MiB 冷挂载在 90 秒内未进入 Xshell，日志没有额外 fault/panic，
  原失败报告保留，该轮根因仍未确认。本记录的四核客体使用超过旧 96KiB 上限的
  256KiB 场景。后续 [8a302ca9](8a302ca9_f26_3mib_native_cold_mount.md) 保持相同
  生产代码，只把 runner 输入和观察窗显式参数化：唯一单核 3MiB 客体在 600 秒窗内
  通过五项检查，Files 到 Xshell 实测 90.900812 秒，完整 3MiB 离线读回一致。
  该新增资格不改写旧轮超时事实，也不声称多核 3MiB 已验证。
  只读核查确认恢复会遍历全部被根引用的数据／索引页，每次成功的 4KiB NVMe 读
  执行 Identify Namespace、NVM Read、Identify Namespace；仅 768 个 payload
  页就对应 2,304 条命令，这是静态工作量而非该失败轮的实际完成计数。CQ 未就绪
  才等待 1ms，并非每条命令固定等待。监督管理在 Files 完成同步恢复并进入 IPC
  循环之前等待服务，因此不能仅凭 host 的 90 秒提示符超时判断死锁或断言只是慢；
  该轮没有队列进度和每页耗时证据。本次未改扫描或 NVMe 等待策略。
- 本组不扩大掉电、驱动故障、混合负载或完整生态矩阵，不更改 main，不代替维护者
  合并各模块 PR。后续资格从上述公开 tree 和每个模块的真实边界继续。
