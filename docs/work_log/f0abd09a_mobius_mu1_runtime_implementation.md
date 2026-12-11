<!-- SPDX-License-Identifier: Apache-2.0 -->
# f0abd09a · Mobius MU1 常驻会话预览

2026-12-11。实施基线为 `eb375025`（MU0 主线 `6eb8e152` 加
[MU1 契约 PR #639](https://github.com/Xiao-John/XylophoneOS/pull/639)）。

## 实施范围

用户在 xsh 以 `interactium-session /usr/bin/mobius-session.elf --mu1` 进入预览。
控制器在同一个桌面进程存活期间接受启动请求，按 PID、映像代际和原请求号记录
运行或退出。桌面在 QApplication 初始化前握手，在 GUI 线程上用定时器收取结果。
应用占用三个独立准入槽，第四次启动收到容量错误。省略选项沿用已安装版本的
退出码入口。预览的 ID、安装路径与构建参数见[产品说明](../../src/ports/aurora_desktop/README.md#start-the-mu1-resident-desktop-preview)。

控制器使用 `spawn_verified_file` 核对构建时绑定的桌面和应用 ELF。应用更新后须
用新输入重建控制器。完成 MU3 目录接入前，构建者显式选择应用 ELF 并负责其来源
和相应 SDK/profile。应用消息只能指定已登记 ID。每次会话最多保留 64 个启动结果，
历史耗尽时仍可查询。应用退出后立即释放并发槽，注销时取消剩余子进程并读取其终态。
帧字段、期限、失败和兼容语义见[会话契约](../contracts/mobius_session_control.md)。

## 复现

```sh
python3 -B tests/mobius_session_host.py --output build/mu1_host
python3 -B tests/mobius_build_receipt_host.py
python3 -B tests/abi_doc_consistency.py
python3 -B tests/mobius_session_guest.py --system "$XOS_SYSTEM_BUILD" --output build/mu1_guest_final
```

`XOS_SYSTEM_BUILD` 指向同一次普通系统构建的 ISO、manifest 和 SDK。两个输出目录
均使用新目录。客体 runner 从该 SDK 构建实际控制器与专用原生桌面、应用 ELF；
创建新 FAT 工作盘，在 xsh 运行并从串口核对结果。报告保存命令、工具、输入摘要、
资源终值与串口日志。宿主状态机测试使用普通编译及 ASan/UBSan，地址消毒器关闭
泄漏检测。ABI 表及构建回执的迁移检查另行运行。

## 验收与下一步

当前发行验收待绑定 Preview 4 glibc SDK 和同版 Widgets kit，构建 XPK 并在 xsh
及 Pumpkin 中运行同一版桌面、Notes 和独立 Qt 应用；再比较首次可交互时间，完成
20 轮启动/退出和 30 分钟组合运行。Pumpkin 现有验证桌面启动入口还需接入控制器。
真实窗口的正常关闭请求、控制器遭中断的全树清理、服务失联资格和重启恢复范围
依专项契约继续核验。
