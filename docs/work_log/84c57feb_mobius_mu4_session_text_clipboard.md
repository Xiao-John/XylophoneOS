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
应用间往返由 `tests/mobius_mu4_guest.py` 实测，包含写回磁盘、来源窗口退出、
第二次登录及回收。`--split-utf8` 选择真实分片边界输入。两种运行的证据在
实跑后分别登记，本节记录宿主和构建范围。
