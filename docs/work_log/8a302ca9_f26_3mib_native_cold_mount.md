# F26：有界观察窗内的 3MiB 原生冷挂载

日期：2026-12-06。作者：Codex。基线为公开 receipt 分支
`codex/f24-f27-integration-receipt` 的
`2b78fe8135a17304f737df6b85b5af27acd3008f`。

## 范围与改动

此前 [c3e40f27](c3e40f27_application_storage_recovery.md) 的单核 3MiB 冷挂载
在 90 秒观察窗内没有进入 Xshell。原失败报告及其 SHA-256
`0ecd4f48143b2cc4aab2912be06adf42eb05a36a1b9f6a0674d17be7b8ccd473`
保持原样；既有 256KiB 四核资格仍以
[231ee6e4](231ee6e4_f24_f27_integrated_native_runtime_and_storage.md) 为准。

本次只修改 `tests/application_nvme_4k_guest.py` 和本组记录：

- `--seed-kib` 仅接受 256 或 3072，默认 256。准备、原生读取和完整离线比较
  使用实际大小；检查名字和错误消息同步显示实际 KiB。
- `--startup-timeout` 默认 90，限制为 90..600 宿主秒，超出范围在准备输入前拒绝。
  报告记录种子大小、观察窗、实际 supervisor 等待耗时和 Files 到 Xshell 的耗时。
- 五项原有存储断言及后续命令期限不变。没有修改内核、服务、存储核心、NVMe
  驱动、扫描策略或等待策略，也没有新增 ABI 或探针。

`files_to_xshell_host_seconds` 使用宿主单调钟，起点是串口接收方观察到
`name=files bootstrap=trusted_segments`，终点是首个 `xsh> ` 提示符。
它包括这两个观察点之间的启动工作，不是单独的挂载计时或稳定性能指标。
未见提示符时该字段为 null；`startup_host_elapsed_seconds` 仍记录实际等待。

## 唯一构建与运行

沿用固定 `xos-sdk-glibc-preview-3`：GCC 16.2.0、Binutils 2.47.20260726、
NASM 3.02、QEMU 11.1.3。runner 已改变，故重新绑定源码并完整构建一次：

```sh
python3 scripts/build.py --output-dir build/f26_cold_mount \
  --nvme-block-instance 49 --dma-remapping-required \
  --application-volume-start 0 --application-volume-blocks 4096
python3 tests/application_nvme_4k_guest.py \
  --system build/f26_cold_mount --output ../build_f26_cold_mount/guest \
  --cpus 1 --seed-kib 3072 --startup-timeout 600
```

Q35 TCG、1 CPU、512MiB RAM、NVMe namespace 1、4096 字节逻辑块、required
Intel VT-d，整盘应用卷为 4096 个 4KiB 块（16MiB），没有 FAT。
种子实际落盘 3,145,728 字节，SHA-256：
`1187f1dab40ddb878fc31de0fdf607f9ee45a45110ac411f1e9aaac7d83706eb`。

完整构建 exit 0，Build ID 为 `9fadceb1af90593b`，source SHA-256 为
`9fadceb1af90593bdda83d5ff55a3e145199edb07a959c72335958c9d3c26a96`，
kernel 为 1,454,096 字节。构建绑定的 runner SHA-256 为
`94c401fdf680ff5b4c2cb61ec5c7824b2feb4fb3cbed324f47c549d298bcf0e3`。

唯一客体 exit 0。Files 创建到 Xshell 的宿主实测耗时为
**90.90081249099967 秒**；发送 `run` 后的 supervisor 等待为
**90.88358857200001 秒**。宿主调用的整轮准备、运行、退出和离线校验共约
109.136 秒。没有再运行第二轮或改变后续命令期限。

```text
PASS vtd_4kn_native_mount_and_read_real_3072kib_file
PASS real_4kn_cross_page_write_sparse64_and_flush
PASS healthy_application_only_recovery_busy_preserves_consumer
PASS actual_nvme_geometry_flush_counters_and_absent_fat
PASS offline_exact_3072kib_preservation_and_sparse_readback
APPLICATION_NVME_4K_GUEST_PASS
```

原生读取 3MiB 文件尾部成功；跨越 4096 字节边界的覆盖和超过 4GiB 的稀疏写入
成功。对象 ID 保持 1、内容代次为 4、最终逻辑长度 4,294,971,400 字节。
实际成功完成 6 次 flush。退出后完整导出 3MiB 并逐字节比较含修改的预期内容，
稀疏区域的两个前导零字节和 `persist4kn` 也完全一致。

串口确认 `runtime online=1` 和 `isolation=vtd active=1 default=deny`。
没有非预期 fault、panic 或失败标记；唯一 fault 仍为既有启动隔离探针 PID 5，
vector 14、RIP `0x40000060`、CR2 `0x100000`，按完整身份核验后确认预期终止。

## 证据

系统产物在 `build/f26_cold_mount`，客体原件在
`../build_f26_cold_mount/guest`。`verify_evidence_index.py` 核对客体平铺 manifest
6/6、系统 manifest 的 artifacts 字段 342/342，全部匹配。

| 产物 | SHA-256 |
| --- | --- |
| System `manifest.json` | `344ea889bd0a32b13d0cd5b73f74ca191743a7a1e9d6c7c937149a273c6e2e1e` |
| `xos-install.iso` | `047a94a0472f4274607739c5426cdde7b2b8fb020e66822bac3ae201e15cbb05` |
| `kernel.bin` | `70e77216d54571b7b3006504a5289c8ad1270c95c9852856bc2963ae065cd6b0` |
| Guest `report.json` | `e06c2edc043ab947bbed894d546d5dfceb4ba5d1f08827007aed8c3f56dcf7b7` |
| Guest `manifest.json` | `f0d5822d816c0ed399d6bff3fa48b732a44fbe668fa86dd36b72402a8d2d4b62` |
| Serial log | `ab40456fc1b49b7762e48acdee97d2a5edc25dc4c488225e9d37d8de264ee874` |
| 完整 3MiB 读回 | `ca2a221336b40ae5d7630df11724b0ea1ecd52751de1a911316fc884588ec9c7` |
| 稀疏尾部读回 | `3a44a30cdf93e54a5c249c10e0c063b4222cd058cae9d608c237aa28494a3bcf` |
| 客体执行后卷镜像 | `4137fe55ac0162245ea44b0d976abc1335cb6b9ab8e1eca389ac5186265bdd33` |

## 结论边界与交接

新增证据确认本轮单核、真实 3MiB 文件在 600 秒观察窗内冷挂载并完成原有全部
消费者检查。实测耗时超过 90 秒，但不据此反推旧失败轮的实际进度、性能根因或
每次启动耗时；原失败事实没有改写。最终组合 receipt 的原限制已补充本记录链接。

本轮未运行多核 3MiB、并发存储、4Kn FAT、设备故障注入、掉电或物理硬件矩阵。
存储容量、对象数、格式兼容和 DMA 生命周期边界保持既有契约。独立提交后交由
主线立即创建 PR，后续可以从此源码与证据继续，不需要重跑本轮来补齐已通过项。
