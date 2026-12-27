# 4d2611d1 MWH XCB 名称与独立 Ubuntu Xvfb 帧对照

2026-12-27。接续[首轮 XCB 客体](09eb68b1_mwh_x11_linux_xcb_guest.md)与
[本地套接字名称](ef14ad5e_mwh_unix_names.md)，使用增加地址断言后的同一份
Linux x86-64 ELF。独立 Ubuntu 与 XOS 的单核、四核均通过显式路径和自动连接。
两档 CPU、两种连接各比对红绿两帧，八项窗口 RGB 摘要全部一致。

## 重放

以新目录为 `OUT`，按[首轮输入与客体步骤](09eb68b1_mwh_x11_linux_xcb_guest.md)
准备 `ubuntu`、`headers`、`xcb`、`guest-1` 和 `guest-4`。宿主实测 macOS arm64、
Python 3.12.15、Pillow 13.0.0、x86_64-elf GCC 16.2.0、QEMU 11.1.2 TCG，
另需 `ar` 和 `zstd`。下列命令在仓库根执行。缓存备齐后可省略 `--fetch` 离线重放，
每次使用新的启动文件和证据输出目录。

```sh
python3 -B tests/mwh_linux_control_inputs.py --packages "$OUT/packages" \
  --output "$OUT/boot" --with-x11 --fetch
for cpu in 1 4; do
  python3 -B tests/mwh_x11_linux_control.py --guest "$OUT/guest-$cpu" \
    --inputs "$OUT/ubuntu" --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" \
    --kernel "$OUT/boot/vmlinuz" --busybox "$OUT/boot/busybox" \
    --packages "$OUT/packages" --output "$OUT/control-$cpu"
done
```

[Ubuntu 工具锁](../../tests/fixtures/mwh/linux_control_inputs.json)与
[组件登记](../../licenses/components.json)覆盖 Jammy amd64 两个启动包和 31 个
对照包。准备器核对原包长度、SHA-256 和包内版权页，选取内核、BusyBox 及 325 个
Xvfb 相关成员。单独省略 `--with-x11` 可以只准备进程对照所需启动文件。测试中
删除临时缓存的一份 libaudit1 再获取，全部校验通过，两份启动文件逐字节一致。
早期探索发现缺少 liblz4 和 libcap，补齐后按实际依赖形成该锁。外部工具用于
独立 Linux 客体，仓库只登记来源和校验数据。

[对照运行器](../../tests/mwh_x11_linux_control.py)核对 XOS 的客体回执、串口、
Linux 构建输入、原始客户端和 MWH，重读每张 800×600 扫描输出，截取原点
(96, 88) 的 320×200 窗口。仅交叉编译 [XTEST 驱动](../../tests/fixtures/mwh/x11_control.c)。
在 384 MiB、无网卡的 QEMU 中启动 Ubuntu 5.15.0-25-generic 与 Xvfb
`2:21.1.3-2ubuntu2`。通过 `-displayfd` 等待 Xvfb 就绪后，驱动映射窗口并赋焦，
以 XTEST 发送 A 和 Q。独立客体的 GetImage 取出每帧 64,000 个像素，逐行按 RGB
计算摘要。两轮启动使用相同的 initramfs。

## 实测

XOS 中每轮显式路径的 getsockname/getpeername 为 1/2 次，自动入口为 1/3 次，
余下 ENOSYS 为 334。两端均先报告 PATH、后报告 ABSTRACT，完成 Expose 红帧、
A 触发绿帧和 Q 关窗。Linux 两次启动各记录两个零退出码。范围为单客户、单窗口
的连接、键盘和窗口内容，未覆盖多客户竞争、长时间运行及窗口外桌面像素。

| 对象 | SHA-256 |
| --- | --- |
| 系统源码 | `4a12f3599210fa7b989dd627ab687a46238582321257fd4bfbe3c21abf6c5e9d` |
| 系统 ISO | `aeadad35a6a299407266403c104eb69e448bbb498c2132e9c408c36a5e930b72` |
| SDK 清单 | `a8868704a7e1e7a331b2770b6f8172d78d9c1cc6a51d599851d2b398989c70e0` |
| MWH | `9c10e60340d6e21b1f8a16618e963a109315880b7d678dcad4de0efc6b2d7547` |
| Linux 客户端 | `6dcc55afd25750b5e74608f5da4c7f6025d2bc4e18da82d2f4fd9cd747d504f4` |
| 对照驱动 | `92a6d0bc8851ce6076cef3dab2a04aeee4092082b2106c598e8ec9d3a057e32c` |
| Linux initramfs | `d99e7c07f40c89f9969d135d592bc905fd28d798d2a2cbf995cfb11a022a992b` |
| 红帧 RGB | `a140db09c3fd782acb82b8222c5547bfacd2a59dd5b82cb0d40fb2cacd07c725` |
| 绿帧 RGB | `cc0a49bec15f1893cf0b5162cee77a3345396ccb56af8f3a43f6b6313dc3b62a` |

[公开串口](../reports/mwh_x11_control_1227/manifest.json)仅将原始 CRLF 统一为 LF。
原始字节和报告摘要如下，重跑时内核关机时间可变。

| vCPU | XOS 客体 report.json | Linux 原始串口 | Linux report.json |
| --- | --- | --- | --- |
| [1](../reports/mwh_x11_control_1227/serial_1.txt) | `16768405297b9f87ea7920499ece9ec61aa90ae8d54f86606827a0cf45572ab2` | `86435e544745b75cc913169573920acca8ae3ce9b1a5319b3d4c0eddcf7fc46a` | `98496823af8886e6f32ee2ae163288b093150329b8c64aac8a48b343cc452f0d` |
| [4](../reports/mwh_x11_control_1227/serial_4.txt) | `118d327313d98a5f9f250a5a1de32ed7fc34594e33652aa02d63c581717bb7b7` | `a01d1a9ca8f54bf9d1bff970d74186480760d1d45d68f28d581af122090b2bfa` | `b52bbc870dd9db8ee93539100e8670567ce2240e494afa3bbaed9970f895dd69` |

宿主对真实证据的副本逐项做了十二个负例。Linux 串口中替换对端、增加反向对端、
替换帧摘要、非零结果、错误 CPU 数、错误按键、替换 ELF 摘要、重复入口均被拒绝。
XOS 中替换 PNG、替换 ELF、改变对端并同步改写串口摘要也被拒绝。最后一个用例
对等长 BusyBox 原包改一字节，准备器在解包前拒绝。
