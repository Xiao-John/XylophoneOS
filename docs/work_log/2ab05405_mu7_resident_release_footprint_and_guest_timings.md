<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 2ab05405 · MU7 常驻桌面发行体积与启动计时

2026-12-28。[两组独立启动与串口](../reports/mobius_release_1228/README.md)。

文件启动先读完整 ELF 并核对摘要。装载段以外的符号同样占用读盘和验证时间。
常驻 Release 在最终链接时使用 `--gc-sections,--strip-all`，先丢弃不可达节和
调试、符号信息，再记录三个应用的摘要、链接控制器和制作 XPK。调试构建保留符号。
重链接器只增加这一组组合选项。由 Ninja 导出两个实际链接计划，分别有 55、29 项，
从暂存的对象、静态库和 SDK 以目标 g++ 重链，两个静态 ELF 均与原产物逐字节一致。

## 复建

系统和基线产品取 `38de958045f6ca9190be448588123d21d6a61a1a`（`appearance_qpa`）。
对照产品在同一份源码上仅覆盖本次 `src/ports/aurora_desktop/glibc/CMakeLists.txt`。
两者使用同一份 glibc SDK、Qt Widgets、输入法和两版 Palette。逐一比较四组回执，
将源码和输出目录前缀归一后，每组 431 个输入只有上述一项摘要不同，构建命令、
目标工具、SDK 和套件摘要、批准包均相同。控制器内嵌摘要随应用一起更新。

以下变量为绝对路径。系统在基线源码执行 `python3 -B scripts/build.py --quiet-demos-on-launch`。
在两份独立源码根中分别使用新的 B 和 X，沿用
[桌面套件与系统](1daf8e4d_interactium_shared_buffer_placement_for_qt_and_j.md)的输入。

```sh
mkdir "$X"
python3 -B src/ports/aurora_desktop/glibc/build.py --sdk-build "$SDK" \
  --sdk-profile "$PROFILE" --widgets-kit "$KIT" --widgets-kit-sha256 "$KIT_SHA" \
  --shell-python "$QT_PYTHON" --resident-shell --session-clipboard --session-appearance \
  --pinyin-inputs "$PINYIN" --catalog-package "$PALETTE_1" --catalog-package "$PALETTE_2" \
  --jobs 2 --output "$B"
for app in mobius notes qt_demo; do
  set --
  if [ "$app" = mobius ]; then set -- --session "$B/mobius_session.elf"; fi
  python3 -B scripts/package_desktop_products.py "$app" "$B/$app.elf" \
    --sdk "$SDK" --profile "$PROFILE" "$@" --output "$X/$app.xpk"
done
python3 -B tests/mobius_mu1_product_disk.py --profile "$PROFILE" \
  --kit-manifest "$KIT/manifest.json" --build "$B" --mobius "$X/mobius.xpk" \
  --notes "$X/notes.xpk" --demo "$X/qt_demo.xpk" --output "$X/disk"
```

测量顺序为基线、精简版、独立 Virtio 探索、精简版、基线。每次指定新 OUT。
S 指向基线源码，W 指向含本次测量器的源码。

```sh
PYTHONPATH="$S/tests:$S/scripts:$W/tests" XOS_QMP_TRANSPORT=pipe \
  "$QT_PYTHON" -Bu -m mobius_mu7_startup_guest --system "$S/build" \
  --build "$B" --profile "$PROFILE" --packages "$X" --installed-disk "$X/disk/installed.img" \
  --cpus 1 --rounds 1 --load-timeout 450 --work-disk-backend ata --output "$OUT"
```

## 存储探索

同一组 3,305 个系统源输入另建 `98c44bb9c6252647`，增加
`--virtio-block-instance 49 --trusted-dma-without-remapping`，测量器选择
`--work-disk-backend virtio` 和对应系统。QEMU 设备 06.0。
串口显示控制器 PID 12 已启动。虚拟机运行超过 100 秒仍未收到
`MU1_SESSION_STARTED`，主动停止该次试验。后段与 ClarkE 编译有重叠。
此档无可用首屏时间，比较只计默认 ATA。后续应分解请求批量与完成等待，
单独测量驱动轮询未完成时 `native_wait` 的休眠成本。
