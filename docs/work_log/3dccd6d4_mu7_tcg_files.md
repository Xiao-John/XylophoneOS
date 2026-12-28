<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 3dccd6d4 · MU7 单核 TCG 首屏与 Files 只读快照

2026-12-28。远端 #700 和 #701 依次合入 main，第二次合并为 `123383d7`。
本地 `c0b67a17` 合并该版本与已有桌面开发线。对照使用这个系统和
[精简版产品](2ab05405_mu7_resident_release_footprint_and_guest_timings.md)。
`59b262d0` 改进读取和页复制，`92a68049` 推迟创建隐藏的设置控件。
下列正式测试从 `92a680496cac2d140a6b10c2aa434ab34f04ebad` 导出。两种
x86 系统的 3,451 项源码输入逐一核对相同，四份程序各核对了 431 项构建输入。
[结果与回放](../reports/mobius_first_frame_1228/README.md)。

## 定位与修改

装载器的临时计时按准备、读、摘要、子进程映射分段。合流基线的 ATA 诊断样本中，
读取 10.44 秒，摘要 0.75 秒，映射 1.25 秒。改用批量读取后一次 ATA 诊断读为
3.88 秒，同版 Virtio 为 1.63 秒。两次读数来自不同启动的客体单调钟，
正式首屏另用宿主墙钟，去掉诊断控制器。

- [Files op46](../contracts/files_pin_snapshot.md) 只读已持有的内容 pin，按绝对偏移
  每次传递至多 256 KiB。通过已有 sys88 单次委派给经过认证的会话，双方释放句柄。
  控制记录放在固定消息的数据区，内联文件长度为零，与已有 glibc 消息检查兼容。
  最初使用 value 字段的草案无法通过该检查，已舍弃。
- 有余量的静态映像仍在原 pin 上核对全文件 SHA-256，完整通过后才装载。
  整页直接从刚验证的私有快照交给 process_map，边界页补零，纯 BSS 请求零填充。
  页分配器已清空 grant 的全部物理页。RAM 快照、ATA 读回、Virtio 数据区按字复制，
  保留非对齐访问、精确尾长与 DMA 读前清空。设备寄存器与完成检查沿用原宽度。
- Files 每轮核对已知会话，定位读和空闲时至多跳过七轮空槽探测。
  会话变化、读取失败与其他操作立即恢复探测。内核调度器继续按 32 页划分 VM 工作，
  单独试验改变续体等待没有首屏收益，最终采用 Files 侧优化。
- 桌面先读用户配置、壁纸与外观，设置页在开窗动画抓图前建好。先收到的状态保留在
  设置对象中。首次显示和重新打开共用控件，也覆盖直接 show 的路径。
- 四核测试遇到一条完整的迁移日志插在 `[interactium-start] pid=` 和数字中间。
  `tests/graphics_guest.py` 只移除完整的调度迁移记录，核对完整的启动字段。
  原串口可解析回 PID 10 和 11，随后用更新的宿主解析器和同一冻结系统重跑四核 op30。

## 复建与验收

在两个空目录分别导出上述提交，保留 Makefile、VERSION、NOTICE、LICENSE、
src、scripts、tests、tools、config、licenses 和 docs/contracts。
在其根目录分别执行以下构建，产物目录记为 V 和 A。Virtio 使用受信 QEMU 虚拟设备
06.0，显式选择无 IOMMU 的测试配置。运行时须匹配系统所选后端。

```sh
python3 -B scripts/build.py --quiet-demos-on-launch --virtio-block-instance 49 --trusted-dma-without-remapping
python3 -B scripts/build.py --quiet-demos-on-launch
```

在 Virtio 源码根中使用[相同的 Qt 配方和打包步骤](2ab05405_mu7_resident_release_footprint_and_guest_timings.md#复建)，
含两版 Palette、拼音输入、外观和剪贴板。B 是 Qt 产品构建目录，X 是包与安装盘目录。
常规命令从仓库根目录运行，OUT 每次取一个新目录。

```sh
export XOS_QMP_TRANSPORT=pipe PYTHONPATH="$PWD/tests:$PWD/scripts"
"$QT_PYTHON" -Bu -m mobius_mu7_startup_guest --system "$V" --build "$B" \
  --profile "$PROFILE" --packages "$X" --installed-disk "$X/disk/installed.img" \
  --cpus 1 --work-disk-backend virtio --rounds 5 --desktop-only --output "$OUT"
```

完整交互各运行一次，去掉 `--desktop-only`，改成 `--rounds 1`。ATA 使用 A 和
`--work-disk-backend ata`。旧系统对照使用 `c0b67a17` 的构建，先旧程序再新程序，
每次都恢复独立安装盘副本。静态和客体回归从相应冻结根运行。

```sh
python3 -B tests/foundation_boot_host.py --loader-only --output "$OUT/loader"
python3 -B tests/virtio_block_host.py --sanitize --output "$OUT/virtio"
python3 -B tests/virtio_block_host.py --sanitize --apple-vz --output "$OUT/vz"
for cpu in 1 4; do
  python3 -B tests/loader_verified_guest.py --system "$A" --cpus "$cpu" --output "$OUT/small_$cpu"
  python3 -B tests/loader_verified_guest.py --system "$A" --cpus "$cpu" --output "$OUT/large_$cpu" --large
  python3 -B tests/files_read_sweep_guest.py --source "$V/.." --system "$V" --backend virtio \
    --rounds 2 --cpus "$cpu" --output "$OUT/read_$cpu"
  python3 -B tests/files_read_sweep_guest.py --source "$V/.." --system "$V" --backend virtio \
    --rounds 2 --cpus "$cpu" --snapshot --output "$OUT/snapshot_$cpu"
done
```

单核与四核，16 MiB + 3 字节文件各用 65 次快照覆盖全部字节，只有末字节变化也拒绝。
窄预算回退 4,418 次标准读取和 4 次后续装载读取。两档都验证 128 KiB + 3 字节的小文件。
批量读另验未 pin 拒绝、长度和越界、映射窗口已占、保持游标、竞争读者、强制结束、
重开、资源与磁盘队列回收。ASan/UBSan 的装载器和两档 Virtio 模型通过。
Darwin 无法按 Linux 测试给 Python 设置 48 MiB 虚拟地址空间上限，本轮仅计入
`--loader-only` 的两组装载器测试。另行通过文件语义 28 例、恢复 21 例、
身份 30 例与 libc 13 例。Qt 宿主的 shell、文件、常驻窗口和外观四项通过。

设置页另用同一安装盘在 ATA 客体复测。分别使用下列命令及追加 `--future` 的命令，
各取全新 OUT，验证旧版迁移、重新启动和新版只读。

```sh
"$QT_PYTHON" -Bu -m mobius_appearance_guest --system "$A" --build "$B" \
  --profile "$PROFILE" --packages "$X" --installed-disk "$X/disk/installed.img" \
  --load-timeout 180 --output "$OUT"
```

Apple Silicon 另从同一提交运行 `make xew`、`tests/xew_host.py`、
`tests/aarch64_sdk_host.py --system build/xew_guest --platform apple_vz` 与
`tests/xew_smp.py --output build/xew_smp_check --cpus 1 4`。系统 `0b1a24fb5e42fa0c`
通过 6 个 SDK 测试、512/2048 MiB 配置和两档四工作进程回收。
