# 9d12884a · XOS 1.0.0 Desktop ISO 与 XEW macOS Installer

2026-12-28，基线 21c750de。版本、安装方法及对应源使用方法见[发行说明](../releases/1.0.0.md)。

## 两条交付路径

PC 的 `--desktop-boot` 选择启动用户态运行时。Xsh 沿用恢复门、显示服务和现有
Interactium 启动协议，运行工作盘的 Mobius 会话。调试构建仍有串口入口。
`src/boot/x86/setup.asm` 使用 BIOS EDD。两个引导前缀共用一个 FAT32 数据区，
使用 XOSBOOT1，不依赖宿主注入工作盘。两次确认之间检查整个写入区域，先验介质，
分块写入读回，最后提交并读回 MBR。断电可能留下部分数据，使用新空盘重新安装。

XEW 使用 `make package_xew_pkg`，VERSION 纳入原生 AArch64 构建源集合。
Swift 运行程序剥离调试路径后重新使用虚拟化权限签名。
pkgbuild 加 productbuild 安装到 /usr/local，实例数据仍归当前用户。
`tests/xew_installer_smoke.py` 验证实际展开的组件与清单、命令、输入和同步停机后读取。

## 构建与检查

使用 GCC/G++ 16.2.0、Binutils 2.47、NASM 3.02、QEMU TCG。
按 glibc 套件配方准备同一 profile、Qt 6.8.3 Widgets 套件与输入法材料。
`src/ports/aurora_desktop/glibc/build.py` 使用 `--resident-shell --session-clipboard
--session-appearance --pinyin-inputs`。按 `scripts/package_desktop_products.py` 生成
mobius、notes、qt_demo 三个 XPK，使用 `tests/mobius_mu1_product_disk.py` 生成
已核验的 512 MiB 卷。使用 `scripts/build_dash.py` 的 glibc 模式和
`scripts/build_glibc_daily_bundle.py` 构建命令行工具，sbase 固定于 c546c3a5。

```sh
for disk in virtio ata; do
  python3 scripts/build.py --output-dir "build/desktop/$disk" --qemu-work-disk "$disk" --desktop-boot
done
python3 scripts/build_desktop_iso.py --virtio build/desktop/virtio --ata build/desktop/ata \
  --desktop "$DESKTOP_VOLUME_DIR" --stock "$STOCK" --dash "$DASH_MANIFEST" \
  --profile "$KIT/profile.json" --output "$ISO"
python3 tests/desktop_iso_guest.py --iso "$ISO" --apps --output "$RUN/virtio"
python3 tests/desktop_iso_guest.py --iso "$ISO" --backend ata --chain --output "$RUN/ata"
for reason in cancel small occupied damaged; do
  python3 tests/desktop_iso_guest.py --iso "$ISO" --reject "$reason" --output "$RUN/$reason"
done
python3 scripts/desktop_tool_materials.py --kit "$KIT" --stock "$STOCK" \
  --dash-work "$DASH_WORK" --manager "$XYPM_PROJECT" --output "$MATERIALS/tools"
python3 src/ports/aurora_desktop/glibc/product_relink.py stage --with-apps \
  --build "$APPS" --widgets-kit "$WIDGETS" --widgets-kit-sha256 "$WIDGETS_SHA" \
  --sdk-build "$KIT/sdk" --sdk-profile "$KIT/profile.json" --qtbase "$QTBASE" --output "$MATERIALS/desktop"
python3 scripts/verify_desktop_release.py --iso "$ISO" --materials "$MATERIALS"
make package_xew_pkg
python3 tests/xew_installer_smoke.py build/XEW-1.0.0-arm64.pkg
```

## 阶段实测

- 初测 Virtio 系统 bbdd80d55c0c6203 与 IDE 3f4081d37d09b170。IDE 首次探测读到了
  从盘状态，改为显式选择主盘后通过安装、直接引导及移除光驱后的冷启动。
  Virtio 冷启动后用鼠标启动 Demo 和 Notes，收到方向键输入。
- XEW 的 AArch64 客体 fbb3dcaa1f6b6b44 通过安装包 106 件成员检查和实际 VZ 读回。
  另验独立归档的工作盘种子、终端交还、SDK、标准输入和冷启动。
- 命令行工具去掉调试段，校对装载段并逐字节重链接。四件 Qt 程序的材料按格式 2 绑定。
  初测镜像含构建机路径，交付需从独立目录重建并重新核对镜像。
  最终交付以发行页 `CHECKSUMS.sha256` 和同版实物回执为准。
- 此发行的产品范围见版本说明。未测物理机、安装期间断电恢复及全局覆盖安装 macOS。
  后续维护时在空目录重验对应源码包重链接和虚拟光盘的空盘安装。
