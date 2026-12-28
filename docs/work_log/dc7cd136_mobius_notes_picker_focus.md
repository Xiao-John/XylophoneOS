<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# dc7cd136 MU5 Notes 改名提示与焦点恢复

2026-12-28。接续 [MU5 首轮文件选择](f4336084_mobius_mu5_notes_file_picker.md)。
首轮重名后，输入新名字时原有错误一直显示到下次保存。新增宿主断言后，
原实现停在 `editing the filename dismisses the old conflict`。

`src/ports/qt6/editor/file_picker.hpp` 区分目录不可用和当前另存为失败。
在可用目录内改名或选中另一份文件时，提示恢复为「使用新名字，保留已有文件」。
只改名字无法恢复目录，遇到目录读取错误仍显示原因并禁用保存。
切换到别的窗口再回来，尚未改名时保留重名提示和待改的选区。

## 宿主测试

`tests/fixtures/mobius_picker/picker_cases.hpp` 在 Qt offscreen 中创建带独立输入框的
第二个顶层窗口。先确认新窗口实际获得焦点，再切回原窗口并确认焦点回原控件。
三次切换分别验证文件列表当前项及选择、文件名局部选区与光标和文档插入点、
重名后的全选与错误提示。另验证文件名输入、点击另一行、缺少工作目录的提示行为。
最小窗口仍为 640×434。工具版本与运行方法沿用首轮宿主测试。

```sh
python3 -B tests/mobius_mu5_files_host.py --output "$OUT/normal" --jobs 1
python3 -B tests/mobius_mu5_files_host.py --output "$OUT/sanitized" --jobs 1 --sanitize
```

两份宿主快照分别在首轮组合候选及首轮 x86 主线提交 `7aff6881` 的基础上，
仅更新上述两个文件。各快照普通及 ASan/UBSan 各通过 13 组，每次核对全部
118 个输入和 Ninja 识别的 57 个项目依赖。来源集合摘要以键名排序、
无空白的 `sources` JSON 计算。

| 快照 | 来源集合 SHA-256 |
|---|---|
| 首轮组合输入更新两项 | `1e3e95ca81c54f199975c8d886aceaf3ad2c18a981a6235fd22ceb0d0fdc8c74` |
| 7aff6881 更新两项 | `f1893ff636d9de7a1a1991d0233cfb14e710b163247c00d0ba1161a9c714ee6b` |

两个快照中的文件选择器和夹具 SHA-256 如下。

- `file_picker.hpp` 为 `0ed8e04b6d77e2b1d1a7b4ea66b342360da2a4a3834d395524d45c7548746795`
- `picker_cases.hpp` 为 `8e7a30c7cbb31803f4745a6669595ad6660b64085998eb4bdeb1d57a30403b4b`

## 客体重放入口

在首轮 `tests/mobius_mu5_files_guest.py` 命令末尾追加 `--picker-focus`。
选中含 NUL 的文件后，在 Dock 右键菜单最小化 Notes，点击 Dock 恢复并直接回车。
预期拒绝该文件。另存为同名冲突时再最小化和恢复一次，直接键入 `result.txt`。
文件名应整体替换，继续执行保存、两次 Ctrl+S、同步、注销、冷启重开和磁盘比对。
最小化与恢复操作核对同一窗口对象、焦点离开与返回、扫描输出和控制器成功回执。

本次用 [MU2 串口](../reports/mobius_resident_1227/qt_serial.txt)中的实际窗口管理
记录和首轮 MU5 扫描输出单独复核新增的判定逻辑。正常重放通过，拒绝对象变化、
管理失败、其他窗口得焦、未恢复焦点、菜单动作错误，以及最小化和恢复时各一张旧帧。
这部分是离线检查。添加选项后的两轮客体尚未执行，下一步在包含新头文件和
测试脚本的统一候选上运行，核图并重验资源及盘上内容。首轮客体结论只覆盖旧版本。
