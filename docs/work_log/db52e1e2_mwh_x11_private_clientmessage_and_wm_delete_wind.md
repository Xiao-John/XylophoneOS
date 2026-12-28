<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# db52e1e2 · 私有 X11 ClientMessage 与 WM_DELETE_WINDOW

2026-12-28。接续[双顶层窗口](51db0e8f_mwh_x11_two_top_level_windows.md)，
沿用 [Interactium 关闭委托](../contracts/mobius_multiwindow.md)和私有连接。

## 客户端消息

[协议桥](../../src/user/mwh/x11_protocol.hpp)识别核心请求 25 的 44 字节
SendEvent，仅接受 ClientMessage。目的须为显式的私有窗口或根。掩码为零时
投给窗口创建者，否则须与该窗口所选事件相交。私有根没有客户订阅，
子窗口只有根这一层祖先，因此传播至根不会产生投递。PointerWindow 和
InputFocus 两种特殊目的尚未接入。8、16、32 位格式均保留客户端的
window、类型和 20 字节数据。回复置合成事件位，使用连接的请求序号。
内嵌 window 只作为消息数据。该路径不派发原生输入或管理操作。

## 桌面请求关闭

[原生桥](../../src/user/mwh/x11_bridge.cpp)在 hello 上协商已有的 bit2、bit3。
收到 input_kind::close 后，仅检查事件目标 XID 当前的 WM_PROTOCOLS 属性。
若其类型为 ATOM、格式为 32 且含 WM_DELETE_WINDOW，则投递一条合成
ClientMessage，类型 WM_PROTOCOLS，数据依次为 WM_DELETE_WINDOW、
采样时的单调时钟毫秒数及三个零。忽略未登记或格式错误的关闭协议。
协议查询不占用动态原子槽。关闭请求保留按键、按钮、焦点及窗口的生命期，
客户端自行选择保存、取消或销毁。

## 验证

在仓库根执行以下两条命令，[宿主测试](../../tests/mwh_x11_protocol.cpp)
普通与 ASan/UBSan 各 12 组通过。新增两组逐字节发送和接收，覆盖掩码、
无订阅、合成事件位、请求序号、双窗目的、错误长度及格式、销毁后的 XID、
关闭协议的类型和格式、重复登记、删除、按住鼠标时请求关闭及释放。

```sh
python3 -B tests/mwh_x11_protocol_host.py
python3 -B tests/mwh_x11_protocol_host.py --sanitize
```

客户程序在实际桌面请求关闭时的交互和回收仍待客体复验。

## 目标构建

从 `daf7c3f9` 导出 Makefile、VERSION、LICENSE、NOTICE、src、scripts、tests、
config、licenses、docs/contracts 和 docs/e04_loader_sdk.md，覆盖本次两份
桥接文件和宿主测试，使用 x86_64-elf GCC 16.2.0 编译。
`python3 -B scripts/build.py --quiet-demos-on-launch` 生成系统 `62da1bacf467cc82`。
`python3 -B scripts/build_mwh.py --system build --output build/x11_mwh`
用对应 SDK 完成静态链接，回执为 `built_unverified`。本次 MWH ELF 的 SHA-256
为 `1a915528966ccd689d96577168c650e5b68e8de2f5c5959963e36c774e58f765`。
