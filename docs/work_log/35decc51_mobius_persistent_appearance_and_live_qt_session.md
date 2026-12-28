<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 35decc51 · 会话配色、持久设置与运行中窗口

2026-12-28。适用于选择 `--resident-shell --session-appearance` 的 Qt 桌面。
设置格式和 Interactium 操作见[会话外观契约](../contracts/mobius_appearance.md)。
[实际画面、串口与结构化结果](../reports/mobius_appearance_1228/README.md)。

## 保存与发布

1. 桌面用 Files 读取最多 4,096 字节的设置。v1 初次载入使用 Midnight。
   在设置页明确选择配色时才把偏好写入 v2。写入经过暂存、同步、提交、
   再同步和回读。提交结果不确定时，界面要求重新打开会话核对。
2. 通过受认证的桌面连接发布配色。选择 hello bit5 与 bit3 的应用用 op31
   同时获得输入和最新配色。原有 op27 应答保留。QPA 在应用线程上通知 Qt。
   外观变更时保留窗口身份、焦点状态、编辑内容和文档修改标志。
3. 保存与发布各有状态。磁盘读到过高版本或无效数据时，使用默认配色并关闭写入。
   实测中 v3 的未知字段和原始字节均得到保留。

## 宿主

`tests/interactium_admission_host.py` 的普通和 ASan/UBSan 构建合计通过 20 套，
另有 7 个严格编译配置。服务用例包含连接身份、发行者隔离、回复容量、重复提交、
窗口关闭与重新连接。设置编解码和 Files 阶段故障见
`tests/mobius_preferences_host.py`。Qt 6.12.0 offscreen 分别运行
`aurora_shell_test`、`mobius_files_test`、`resident_window_host` 和
`mobius_appearance_host`，覆盖预览、窗口手势、文件管理、旧版迁移、
新版本回读、保存失败重试及运行中调色板更新。截图输出到独立目录。

## 还原与实测

`tests/mobius_desktop_snapshot.py` 使用两条历史与临时 Git 对象目录。
无参数时依次复核文件选择器、第一轮拼音、修正拼音、集成外观四个树号。
指定 `--stage files`、`--stage pinyin_initial`、`--stage pinyin` 或
`--stage appearance` 并提供新输出目录，能单独提取对应的源输入。
三个较早阶段用于回放原始回执，第一次拼音试验保留了当时的字体覆盖问题。
本组使用 `0c5bf128936fadc8020e622a87d7b23337d3427f`，已对重新提取的源码
逐项核对 3,305 个系统输入和四份各 431 项的应用回执。配套工具、静态 Qt
Widgets 6.8.3、Palette 两版及拼音输入分别按
[已安装应用](../reports/mobius_installed_apps_1227/README.md)和
[拼音输入](a9e604ba_mobius_mu6_input.md)准备。

以下变量使用绝对路径。`SRC`、`B`、`X` 和 `OUT` 选择新目录，`KIT` 包含
已核对的 `sdk` 与 `profile.json`。`PY` 具有 Pillow，`RUNNER` 指向当前检出树的
`tests/mobius_appearance_guest.py`。系统、四个 ELF 和三包安装盘均在冻结源码上构建。

```sh
python3 -B tests/mobius_desktop_snapshot.py --output "$SRC"
(
  cd "$SRC" || exit 1
  set -e
  python3 -B scripts/build.py --quiet-demos-on-launch
  python3 -B src/ports/aurora_desktop/glibc/build.py \
    --sdk-build "$KIT/sdk" --sdk-profile "$KIT/profile.json" \
    --widgets-kit "$WIDGETS" --widgets-kit-sha256 "$WIDGETS_MANIFEST_SHA256" \
    --resident-shell --session-clipboard --session-appearance --pinyin-inputs "$INPUTS" \
    --shell-python "$PY" --catalog-package "$PALETTE_1" --catalog-package "$PALETTE_2" \
    --jobs 2 --output "$B"
  mkdir -p "$X"
  for app in mobius notes qt_demo; do
    set --
    if [ "$app" = mobius ]; then set -- --session "$B/mobius_session.elf"; fi
    python3 -B scripts/package_desktop_products.py "$app" "$B/$app.elf" \
      --sdk "$KIT/sdk" --profile "$KIT/profile.json" "$@" --output "$X/$app.xpk"
  done
  python3 -B tests/mobius_mu1_product_disk.py --profile "$KIT/profile.json" \
    --kit-manifest "$WIDGETS/manifest.json" --build "$B" --mobius "$X/mobius.xpk" \
    --notes "$X/notes.xpk" --demo "$X/qt_demo.xpk" --output "$X/disk"
)
export XOS_QMP_TRANSPORT=pipe
for run in switch future; do
  set --
  if [ "$run" = future ]; then set -- --future; fi
  "$PY" -B "$RUNNER" --system "$SRC/build" --build "$B" --profile "$KIT/profile.json" \
    --packages "$X" --installed-disk "$X/disk/installed.img" --output "$OUT/$run" \
    --load-timeout 1500 "$@"
done
```

系统 `49ce5c56e65f86c4` 在 QEMU 11.1.2、单核 TCG、512 MiB、800×600 VGA
中运行。两个测试各自复制原安装盘。切换一轮的 Notes 与 Demo 进程分别为 14、15，
启动代次均为 1，窗口 2、4、5 最小化后以原编号恢复。两个进程都记录新配色，
Notes 保留修改标志。保存的 v2 设置为 207 字节，重启前后摘要一致。
只读验证时，点击 Daybreak 未触发保存或新发布。共核图 8、2、3 帧。
关停后均为 129,427 空闲页、2 个任务、0 个完成项。外观场景只使用默认英文输入，
同批产品的中文混排另见[Daybreak 实测](../reports/mobius_input_daybreak_1228/README.md)。
