<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# a4fb45e7 · Files 顺序读取与 Virtio 完成等待

2026-12-28。接续[发行版启动测量](2ab05405_mu7_resident_release_footprint_and_guest_timings.md)。
[实测数据](../reports/mobius_io_1228/README.md)。

## 路径

Files 的描述符各有逻辑偏移，物理游标属于共享 FIL。连续读原先每次都调用
`f_lseek`，会重新进入 FatFs 对象验证和设备状态检查。现在每次比较 FIL 的
实际位置和请求偏移，仅当两者不同时定位。`f_read` 仍验证对象，`read_at` 保持
逻辑位置，别的描述符移动共享游标后下一次读取会重新定位。

Virtio 在通知后检查设备状态、几何和完成队列。首次未见完成时，原本会立即执行
`native_wait`，其休眠目标是当前单调时钟加 1 ms，实际调度可能更晚。现在首次
错过完成后最多再读 16,384 次共享 DMA 的 volatile 索引。该次数限定单次请求的
忙等成本，尚未做多平台调参。无论是否看到变化均走原有的设备、几何、屏障和描述符
检查，再次未完成时按原绝对期限休眠。未加并行请求、磁盘缓存或重试。

设备模型在首次未完成之后的时限检查中发布索引。旧驱动运行新增用例报
`FAIL short completion avoids sleeping`，新版保持模型时间不变，另验停滞超时、
复位失败和 DMA 隔离。普通和 ASan/UBSan 均通过。
初次 UBSan 另报宿主模型先将物理地址加到数组指针导致中间指针越界。已改成先算区内偏移再加到数组，并开启 -fno-sanitize-recover=all，复测标准错误为空。

## 重放和复建

```sh
python3 -B tests/virtio_block_host.py --output "$OUT/host"
python3 -B tests/virtio_block_host.py --sanitize --output "$OUT/san"
python3 -B tests/files_read_sweep_replay.py
```

基线为 `38de958045f6ca9190be448588123d21d6a61a1a`。各档使用独立归档源码 S。
poll 只覆盖本次 `src/user/drivers/virtio_block.cpp`，both 再覆盖本次
`src/user/services/files.cpp` 全文件，包括开发线已有的 x86_64 映像机器选择与
属性差异。每档系统清单全部源输入核对，差异见 `files.json`。在 S 下构建，
poll 只需 fast_disk。

```sh
python3 -B scripts/build.py --quiet-demos-on-launch --output-dir build/ata
python3 -B scripts/build.py --quiet-demos-on-launch --output-dir build/fast_disk \
  --virtio-block-instance 49 --trusted-dma-without-remapping
```

从本次开发树运行，每个 S 使用新的输出目录。Virtio 属于显式信任 QEMU 的配置。

```sh
python3 -B tests/files_read_sweep_guest.py --source "$S" --system "$S/build/ata" \
  --backend ata --rounds 1 --output "$OUT/ata"
python3 -B tests/files_read_sweep_guest.py --source "$S" --system "$S/build/fast_disk" \
  --backend virtio --rounds 1 --output "$OUT/virtio"
```

桌面使用前次精简版的三包和原安装盘副本，沿用前次会话启动命令，
分别传入 `--system "$S/build/ata" --work-disk-backend ata` 或
`--system "$S/build/fast_disk" --work-disk-backend virtio`。
