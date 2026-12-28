<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 883e8ece · ClarkE 图册书签与取消中的页面切换

2026-12-28。使用[往返帮助页的同一份 XOS ELF](d19e01e9_clarke_qt_webcore_help_round_trip.md)，
单核 QEMU 11.1.2，系统 `ee6a216738edaae9`，Qt 6.8.3 与 WebCore。
[运行结果](../reports/clarke_cancel_1228/report.json)的系统、磁盘文件、运行库、
目标清单和可执行文件均与前次一致。运行器与输入事件单独记录。

按[Qt 阅读器步骤](../../src/ports/webkit/page/README.md#qt-离线阅读器)准备输入。
沿用 files 快照的系统和 clarke_qpa 快照的 `--xos-source`。在客体命令中
为新输出目录选择 `--cancel-navigation`。所有操作来自 QMP 发送的 PS/2 鼠标与键盘事件。

1. Atlas 首次显示后点击 Bookmark。等到[按钮与页眉圆点](../reports/clarke_cancel_1228/marked.png)
   均完成变化，后者由 Promise 与定时器驱动。
2. 点击 Help，等到[加载画面](../reports/clarke_cancel_1228/loading.png)仍有书签和原页图像，
   且页脚改变。保持鼠标位置再次点击，此时按钮为 Cancel。
3. [取消画面](../reports/clarke_cancel_1228/cancelled.png)显示 Cancelled、Help 和
   原来的文件地址，书签仍在。按 K 后[原页面取消书签](../reports/clarke_cancel_1228/after_cancel.png)，
   红点与按钮均复原，页脚保留 Cancelled。
4. 点击 Close，核对阅读器退出、输入线程回收和图形服务停止。

运行器按固定套件的字体和 800 × 600 布局检查 Cancelled 首字母与后部字形，
并排除带下伸笔画的标签。两轮摸底分别检查连续两次点击以及等到页脚改变后再点击。
正式轮另要求匹配 Cancelled 字形。归档保留后四帧和[完整串口](../reports/clarke_cancel_1228/guest.serial.log.gz)。
[离线重放](../../tests/webkit_navigation_cancel_replay.py)还逐帧核对地址文字区域、
Cancel 按钮两端、Loading 的省略号、书签和图像。将加载帧替换为标记帧、取消帧替换为标记帧
或加载帧、按键后画面替换为取消帧，四种情况均应拒绝。

在安装 Pillow 的 Python 环境运行以下命令。宿主全集通过 119 项。

```sh
python3 -B tests/webkit_navigation_cancel_replay.py
python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'
```

本次覆盖点击后至新页面首帧提交前的本地导航取消。不能由界面观察判定
取消时 WebCore 内部的确切加载步骤。网络请求中止与进程隔离另行验证。
