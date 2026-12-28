<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 84c57feb · Mobius MU4 会话文本剪贴板

2026-12-27。传输、动作和生命周期以 [MU4 契约](../contracts/mobius_clipboard.md)
为准。Interactium 的用户态服务持有两个 1 MiB 缓冲区，只有完整有效的 UTF-8
写入才交换缓冲区。按键到达服务时记录应用、桌面、窗口和焦点代次，只有
窗口实际取走对应按下事件后，才能读或写一次。窗口失焦后再回来需要新的动作。
桌面断连清除内容。所有权属于当前会话，复制源应用退出后仍可粘贴。

共享线格式及原生 SDK 客户端见 `interactium_abi.hpp` 和 `interactium_client.hpp`。
分发、窗口焦点和时钟接入在 `src/user/interactium/` 及 `interactium_service.cpp`。
Qt 6.8.3 的 XOS QPA 只在 Ctrl+C/V 的同步事件内使用跨进程文本。粘贴先按
回复总长完整组装、核对编码，再交给 Qt，并在事件结束后清空临时对象。
`src/ports/aurora_desktop/glibc/build.py` 在 `--resident-shell` 下接受
`--session-clipboard`，给 Notes 与 Qt Demo 各自的 QPA 启用扩展。控制器和
普通 Qt 应用的编译路径相互独立。

## 宿主和产品构建

```sh
python3 -B tests/interactium_admission_host.py --output build/clip_host
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B src/ports/aurora_desktop/glibc/build.py \
  --sdk-build "$KIT/sdk" --sdk-profile "$KIT/profile.json" \
  --widgets-kit "$WIDGETS" --widgets-kit-sha256 "$WIDGETS_MANIFEST_SHA256" \
  --resident-shell --session-clipboard --shell-python "$PILLOW_PYTHON" \
  --catalog-package "$PALETTE_1" --catalog-package "$PALETTE_2" \
  --jobs 2 --output "$PRODUCT"
```

普通与 ASan/UBSan 合计 18 套、7 个严格编译配置通过。
`tests/interactium_clipboard_test.cpp` 通过实际服务和分发器覆盖空文本、
1 MiB 边界、跨 4032 字节片的多字节字符、非法编码、NUL、超长、分片中断、
无按键或错误修饰组合、方向错误、失焦、过期、跨发行者、短回复、来源退出、
映像变化、注销及同图形服务的新会话。

macOS arm64、Python 3.12.15、GCC 16.2.0、glibc 2.44。系统 `5fb5677aae982dcb`
使用本批传输和 MU7 装载器中间版，四个 ELF 和三个 XPK 已重建、装盘。
两轮都在安装过三个 XPK 的工作盘副本上，用鼠标从常驻 Dock 启动 Notes、Qt Demo，
再用真实快捷键操作。2026-12-27 的短文本运行采用 `ee5e1081` 内的驱动，
翌日的跨块运行使用本次增加正文像素和驱动输入校验的版本。实测从 13 到 14
字节和从 4,047 到 4,048 字节均成功。退出复制源后仍可粘贴，同一个 Interactium
服务上注销再登录则完全清空，两次停止服务后均回到 129,434 页、2 个任务、
0 条完成记录。[扫描输出、原始串口和实测记录](../reports/mobius_clipboard_1227/README.md)。

## 精确还原当时的系统与产品输入

系统早于 MU7 共享预算检查和后续多核派发栈改动。只在新的构建目录里还原历史
版装载器。下面的配方已逐项复核 3,216 个系统输入和四份各 386 项的产品回执。
每次构建的原始回执含本地绝对路径，公开记录只保留其摘要、输入数量与相对路径差异。
保留当前源码树运行现行驱动。配套 Palette 及 Widgets 说明见
[应用安装验证](../reports/mobius_installed_apps_1227/README.md)。

```sh
SOURCE=$(mktemp -d)
git archive ee5e1081 -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses |
    tar -xf - -C "$SOURCE"
python3 -B - "$SOURCE" <<'PY'
from pathlib import Path
import hashlib, json, subprocess, sys
root = Path(sys.argv[1])
report = Path("docs/reports/mobius_clipboard_1227")
inputs = json.loads((report / "runs.json").read_bytes())["bindings"]["source_differences_from_base"]
for name in ("fixtures/interactium_peers.hpp", "interactium_clipboard_test.cpp",
             "mobius_mu4_guest.py", "smp_dispatch_stack_guest.py",
             "x86_64_dispatch_stack_test.cpp", "x86_64_dispatch_stack_test.py"):
    (root / "tests" / name).unlink()
subprocess.run(["git", "apply", "--no-index", (report / "loader.patch").resolve()], cwd=root, check=True)
for name, expected in inputs.items():
    target = root / name
    if name != "src/user/loader/load.cpp":
        rev = "ad9a3992" if "webkit" in name else "49964fb4"
        target.write_bytes(subprocess.check_output(["git", "show", rev + ":" + name]))
    assert hashlib.sha256(target.read_bytes()).hexdigest() == expected, name
PY
(cd "$SOURCE" && python3 -B scripts/build.py --quiet-demos-on-launch)
```

在 `$SOURCE` 内按上段构建命令生成四个 ELF，沿用 MU3 的三包打包和
`tests/mobius_mu1_product_disk.py` 装盘步骤。每次测试用新的输出目录。

```sh
export XOS_QMP_TRANSPORT=pipe
"$PILLOW_PYTHON" -B tests/mobius_mu4_guest.py --system "$SOURCE/build" \
  --build "$PRODUCT" --profile "$KIT/profile.json" --packages "$PACKAGES" \
  --installed-disk "$PACKAGES/disk/installed.img" --output "$OUT/split" \
  --load-timeout 1500 --split-utf8
```

去掉 `--split-utf8` 并改为另一输出目录即可复跑短文本场景。短文本首轮按
窗口标题判断时第一幅源窗口可能先于正文完成绘制，已用完整字节和显示选区的后续
帧交叉检查。跨块运行增加真实字形检查，注销之后另查空白区域。
