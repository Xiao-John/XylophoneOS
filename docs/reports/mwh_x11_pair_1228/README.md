<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# MWH 的同连接双窗口

同一份 Ubuntu glibc/libxcb 客户程序创建 A、B 两扇重叠窗口。
点击窗口露出的区域切换焦点，每次按键都由对应的聚焦窗口接收。
下图是四核 XOS 客体的原始 800 × 600 扫描输出。

| 映射 A 和 B，B 聚焦 | 按 M 移动 B 并改为紫色 |
|---|---|
| ![映射 A 和 B，B 聚焦](both.png) | ![按 M 移动 B 并改为紫色](b_moved.png) |

| 点击 (96, 112) 提升 A | 按 A 移动 A 并改为绿色 |
|---|---|
| ![点击 (96, 112) 提升 A](a_raised.png) | ![按 A 移动 A 并改为绿色](a_moved.png) |

| 点击 (190, 82) 提升 B | 按 X 关闭 B，A 接管焦点 |
|---|---|
| ![点击 (190, 82) 提升 B](b_raised.png) | ![按 X 关闭 B，A 接管焦点](a_alone.png) |

| 按 D 再次移动和重绘 A | 按 Q 关闭 A，恢复桌面 |
|---|---|
| ![按 D 再次移动和重绘 A](a_final.png) | ![按 Q 关闭 A，恢复桌面](closed.png) |

A 初始位于 (56, 36)，尺寸为 272 × 186。第一次移动到 (280, 96)，
第二次移动到 (440, 44)。B 初始位于 (218, 82)，尺寸为 250 × 170，
随后移动到 (166, 54)。两窗各自持有标题、画面和按键目标。

每帧比较坐标从 (0, 0) 到 (799, 287) 的 800 × 288 带区。
XOS、Ubuntu/Xvfb 和独立宿主模型在 1、4 vCPU 各阶段的 RGB 一致。

| 阶段 | RGB SHA-256 |
|---|---|
| 映射 A 和 B，B 聚焦 | `9270d18dbb4f2418d4b7a24860d9afd4a118a1a2abfddead2b14fea42035e7ea` |
| 按 M 移动 B 并改为紫色 | `7be024ee0b74dbfe8e52179dc7052573393b367cff74248da9afc588bc5ea2d0` |
| 点击 (96, 112) 提升 A | `7a82fe42b96cb5b464d483d2328a8de68c3e5a3a522e44b81f5c8261d115a40a` |
| 按 A 移动 A 并改为绿色 | `4288fc52580ffc9fea59d989c500dc7d0b46480b404fe5f4002379313bc4b86e` |
| 点击 (190, 82) 提升 B | `929cffbf2bc9b6d2afd45042274b190b2619f2865e67548f58ed7b2a0aae7baa` |
| 按 X 关闭 B，A 接管焦点 | `6d2c0e2ad59ca7c2dae35722323fcf6c03b260366eec8ad27631dd32dec0a7cc` |
| 按 D 再次移动和重绘 A | `2970643ef4bffab6396a41e172c3e4250c3dada5bb995235a20d721873a0ad3a` |
| 按 Q 关闭 A，恢复桌面 | `9cd06ed1ddd1b7eef56cf40cda6a34057043249d2585f8b3bb42d0bf0b97131a` |

| vCPU | XOS | Ubuntu/Xvfb |
|---|---|---|
| 1 | [命令、输入和回收](xos_1.txt) | [对照与 RGB](linux_1.txt) |
| 4 | [命令、输入和回收](xos_4.txt) | [对照与 RGB](linux_4.txt) |

串口文本统一换行、清理行尾空白和首尾空行，并补一个终止换行。
完整过程见[工作记录](../../work_log/51db0e8f_mwh_x11_two_top_level_windows.md)。
