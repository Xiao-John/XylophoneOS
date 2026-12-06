# F26/F27：应用卷与块设备恢复接缝

日期：2026-12-06。基线 `561f6482aca05b4fef67dff66570bf412a10465d`
（`codex/f26-f27-paged-storage-base`），包含已独立发布的 Files 应用卷服务、
VT-d/NVMe 和分页文件数据核心。本组只补这些生产消费者之间的恢复与部署接缝。

## 实现与选择

- `native_ready()` 只读取服务本地状态。新的 `native_recover()` 在打开封存区域前
  撤销旧会话和描述，并明确返回实际恢复结果；失败保持应用消费者离线。
- Files op44 在驱动没有故障且任一配置消费者健康时返回 busy，覆盖 FAT 未挂载的
  应用卷整盘 profile。检查不发几何查询或块 I/O，不使健康句柄、授权和缓存失效。
- 真实设备恢复先 suspend 应用卷、撤销其全部会话授权，再撤销 FAT 挂载、句柄、
  cwd、对象及替换缓存，然后执行现有 quiesce/fresh reopen。不会 close/sync
  旧 FIL 或重放不确定请求。停止证明失败及内核隔离闩锁不因本服务逻辑而清除。
- 只恢复封存布局的实际消费者：FAT 前缀仍要求 512 字节，应用卷 start=0 跳过
  FAT，可直接消费 4096 字节 NVMe。全部消费者恢复后才返回 ok。新认领后的任一
  恢复失败会再次 suspend 两侧并无额外 flush 地关闭后端。卷核心核定 unknown
  根的一次真实恢复屏障仍在新认领后执行。
- 数据页 SHA 损坏或实际存储失败会让应用服务离线，即使卷根仍有效；旧 retain
  不会把故障状态永久挡在 mount busy。无效请求、空间不足和权限拒绝不撤销健康
  状态。内层 mount 验证完成前不打开区域。op36 原有健康无 retain 的显式 remount
  行为保持；没有新增 wire 字段、操作号、SDK 或 syscall。
- `files-recover` 在应用卷整盘部署的监督管理白名单内，仍由真实 bootstrap 双端点
  授权。应用部署最少 67 块，包含 66 块元数据和至少 1 块数据池；实际文件写入还
  需要索引与写时复制空间，最小部署长度不等于可写任意文件。
- QEMU helper 增加有界 `work_disk_logical_bytes`，默认 512，仅显式 NVMe 工作盘
  接受 4096。客体 runner 的 `--cpus` 默认 1，并允许后续组合选择 2/4；本组只运行
  1 CPU，参数放行不构成 SMP 资格。离线文件导入／导出使用单独的 256MiB 传输上限，跟随当前数据池
  profile；metadata commit 保持 128KiB 上限，regular-file、锁、独占输出和整数
  边界检查保留。此传输上限不保证有足够物理块完成同等大小的写时复制事务。

涉及 native adapter、应用服务与 Files 分派器、监督管理入口、构建／建盘边界、
离线文件工具、QEMU helper、窄宿主／客体 fixture 及契约。未修改共享 state/plan。

## 实际验证

宿主使用 Debian C++ 14.2.0；一次最终 ASan/UBSan 配置运行两个实际布局：

```sh
python3 tests/application_storage_recovery_host.py --sanitize \
  --output ../build_f26_f27_recovery/host
```

实际生产 Files、native adapter、应用服务和公开 SDK 被链接执行，仅注入块后端与
已认证内核会话传输。结果：

```text
APPLICATION_STORAGE_RECOVERY_PASS checks=277 layout=application4kn healthy_busy no_io revoke fresh_epoch corrupt_offline failure_closed no_replay
APPLICATION_STORAGE_RECOVERY_PASS checks=281 layout=fat512+application healthy_busy no_io revoke fresh_epoch corrupt_offline failure_closed no_replay
```

覆盖健康 busy 无 I/O、停止前失效、UUID 保持和 mount generation 增长、旧句柄与
子会话授权撤销、实际 payload SHA 损坏转离线及修复后恢复、fresh claim 失败、
恢复读失败后关闭新认领、不证明停止时拒绝继续、无写请求重放。未重复驱动队列、
超时或全文件语义矩阵。Python 编译与 512/4096 QEMU 参数透传及非法参数拒绝通过。

宿主报告：`../build_f26_f27_recovery/host/report.json`，SHA-256
`879c2060d496979b360ab177e77bb1ad518d4aa06f19816a165c74bafea1a2f9`。
平铺清单 SHA-256：
`3ab97c4f97cc98c2431fa72e89df65cea2b4828531f36d6a607325e4429c0447`。

系统使用固定完整 `glibc-preview-3` SDK（GCC 16.2、NASM 3.02、QEMU 11.1.3）：

```sh
python3 scripts/build.py --output-dir build/f26_f27_recovery \
  --nvme-block-instance 49 --dma-remapping-required \
  --application-volume-start 0 --application-volume-blocks 4096
python3 tests/application_nvme_4k_guest.py --system build/f26_f27_recovery \
  --output ../build_f26_f27_recovery/guest
```

最终固定 SDK 构建和单核客体均通过，build ID `82762b4f02647dcc`，kernel
1,413,136 字节。Q35/TCG、512MiB RAM、NVMe 00:06.0 namespace 1、4096 字节
logical/physical block、required VT-d、start=0/4096 块整盘应用区。实际进入 Xshell，
原生挂载校验 256KiB 持久文件并读取尾部；改写 4094 起始的跨页内容，向
`(1 << 32) + 4094` 写入稀疏内容，真实 sync 后健康 op44 返回 busy。观察到
logical_bytes=4096、FAT mounted=0、6 次真实成功 flush。对象 ID 保持 1，最终
size=4,294,971,400、content_generation=4。关闭 QEMU 后完整导出 256KiB 与
稀疏区域，逐字节匹配；来源与产物绑定在运行前后均核对通过。

```text
PASS vtd_4kn_native_mount_and_read_real_256kib_file
PASS real_4kn_cross_page_write_sparse64_and_flush
PASS healthy_application_only_recovery_busy_preserves_consumer
PASS actual_nvme_geometry_flush_counters_and_absent_fat
PASS offline_exact_256kib_preservation_and_sparse_readback
APPLICATION_NVME_4K_GUEST_PASS
```

最终系统 source SHA-256：
`82762b4f02647dcc3aa59ae11432fc6b075284cd164ac10096087f5ada85cb83`。
`build/f26_f27_recovery/manifest.json`：
`eb7af277c525154fd2742c7a01fbb87afc4bbbc97829d3efa0a1766ec7e0fc6b`；ISO：
`15c8105b8abe01366cf0923071df44f3fbc6a739d482847afbd43c7acbfae328`。
客体报告 `../build_f26_f27_recovery/guest/report.json`：
`fe3615813f65fe446363c1939a564805ea1262e5449845c6eed0b13c2d3bf2c1`；平铺清单：
`10c6fed4593e5cd3f1b62de3f2370f5d2277a7c887d4baa0e3967694c40f3a44`。
本组系统与外置产物合计约 98MiB，未覆盖其他线输出。

调试中两项 host fixture 假设已更正：未知内层 version 先被公开 SDK 本地拒绝，
改为合法版本但非零无关字段以到达服务边界；分页核心 recover 本身需要一次真实
屏障，不能把它误计为重放。第一次客体准备在启动 QEMU 前因离线工具旧 128KiB
文件限制失败，随后分离 metadata/file 传输上限并重新构建同一配置；未新增客体
故障注入或扩大矩阵。之后 3MiB 盘实际启动已启用 VT-d，但冷挂载在 90 秒内未进入
Xshell；boot demos 仍运行，没有额外 fault/panic，不能把此项写成通过。本组未做
性能归因，也未改变 NVMe 时序。按用户的快速收敛要求，最终场景使用 256KiB 文件
（超过旧 24 页／96KiB 上限），保留同样跨页修改、64 位稀疏写和完整离线核对。
3MiB 核心／离线资格仍属于先行分页核心工作记录，本组不把它转算为 3MiB 客体通过。
上述失败报告分别保留在外置目录 `guest_preparation_failure` 和 `guest_3mib_timeout`。
3MiB 启动未就绪报告 SHA-256：
`0ecd4f48143b2cc4aab2912be06adf42eb05a36a1b9f6a0674d17be7b8ccd473`。

## 边界与交接

本组不声称 4Kn FAT、实际掉电原子性、物理硬件、SMP 与 VT-d 组合、热插拔，
或客体中注入设备故障后重开的资格。故障恢复由上述真实生产代码的宿主边界验证；
客体只证明实际 4Kn 消费者、屏障、健康恢复拒绝和读回。设备驱动观察仍不冒称内核
DMA 已回收。本 PR 以三个已发布功能的组合依赖为 base，完成后立即单独发布。
