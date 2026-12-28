<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# Notes 文件选择器切换焦点

[窗口操作与文件结果](runs.json)和[串口节选](serial.txt)对应同一轮两次启动。
在文件选择器中切换焦点时，Dock 控制的是同一个 Notes 窗口。下列图像取自
QEMU 实际扫描输出，未叠加标记。

| 画面 | 恢复后的输入 |
|---|---|
| [文件列表](row_restored.png) | 第二行 `invalid.txt` 仍被选中。直接按回车，编辑器拒绝其中的 NUL。 |
| [重名提示](name_restored.png) | `input.txt` 保持全选。直接输入 `result.txt` 覆盖选区。 |
| [冷启动再打开](reopened.png) | 副本保留 `xyzCafé λ` 与第二行，状态显示 27 字节、BOM 和 CRLF。 |

窗口管理动作、实际 QPA 焦点、界面选区、后续键盘操作和最终盘上字节分别核验。
运行记录保留首轮与冷启全部帧的名称，省略与截图和串口文件的交叉摘要。串口按
原顺序选取启动、设置、焦点、窗口动作、输入、文件操作与回收行，统一换行并去除
行尾空白。公开材料由[根清单](manifest.json)覆盖。构建和执行来源见
[工作记录](../../work_log/600224d6_mobius_picker_focus_guest.md)。
