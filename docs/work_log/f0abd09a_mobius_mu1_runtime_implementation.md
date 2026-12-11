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
python3 -B tests/mobius_session_guest.py --system "$XOS_SYSTEM_BUILD" --output build/mu1_guest_final --rounds 20
```

`XOS_SYSTEM_BUILD` 指向同一次普通系统构建的 ISO、manifest 和 SDK。两个输出目录
均使用新目录。客体 runner 从该 SDK 构建实际控制器与专用原生桌面、应用 ELF；
创建新 FAT 工作盘，在 xsh 运行并从串口核对结果。报告保存命令、工具、输入摘要、
资源终值与串口日志。宿主状态机测试使用普通编译及 ASan/UBSan，地址消毒器关闭
泄漏检测。ABI 表及构建回执的迁移检查另行运行。

## 已运行与结果

复验源码为 `8a1f901d`。Apple Clang 21.0.0 普通与 ASan/UBSan 两种模式各通过
202 项模型/帧检查、36 项使用模拟 syscall 的生产客户端检查，涵盖背压、超时后的原
请求查询、迟到响应、退出事件穿插与代际变化。构建回执重定位 4 项、ABI 表一致性
及原生控制器的 GCC 严格告警语法检查通过。

系统 build ID 为 `9844bd656887db44`，目标编译器 x86_64-elf-g++ 16.2.0，
QEMU 11.1.2，TCG、pc-i440fx-10.0、qemu64、1 vCPU、512 MiB。使用同一个原生
应用夹具装入三个独立进程，每个进程及桌面均创建实际 Interactium 窗口。
同一次开机运行完整会话 **20/20 轮通过**。

| 每轮检查 | 实测 |
|---|---|
| 启动与容量 | 三个 PID 各自获准，重复请求返回原 PID；第四次启动返回 resources，随后四个窗口仍分别完成一次布局变更 |
| 应用退出与隔离 | Notes 夹具主动以 7 退出；查询保留原 PID、代际、退出码；另外两个应用仍在运行 |
| 文件身份 | 大小相同、内容变动一字节的 Qt Demo 夹具被拒，查询也返回拒绝 |
| 注销 | 等待并回收两个剩余子进程；每轮结束均恢复 121289 个空闲页、4 个任务、2 条完成记录 |
| 服务资源 | 每轮 grants、attached、sessions、windows、drawables、pending_inputs 使用量均为零；停止图形和显示服务后恢复 129411 个空闲页、2 个任务、0 条完成记录 |

| 本次输入或产物 | SHA-256 |
|---|---|
| 系统构建 manifest | `4921fcd74bdf20c4cad8fce4d310e1fe4cea60a0a6f494dc1ed27a9322971480` |
| 普通 ISO | `b0b80921f3f31595e6fca805ba3cc6cbb81531f76651aa951e369be5b783f293` |
| 原生 SDK 树 | `32ba01baaf909757ce4dc9dd31b45f9d101a3f8743cf9be9539a87203dcc348b` |
| 启动前 FAT 工作盘 | `02efb02df5eddd2ca7c623bb7b011156b71237fe11468c4dddaffff84c219ddc` |
| 控制器 session.elf | `edf7dbd39b2d3733ec52373e786d25bcce9c524cfb96a6c48ef637161ebb01b8` |
| 原生桌面夹具 | `008321a926705d9ade96085122a6a39c7133f83d3120d11399d0ae36b9cf47ba` |
| 原生应用夹具 | `10f60b1dc3f8c219da7b533f90640ea30160c4fce51efa9a1a43b32802d939a1` |
| 同大小的负例 ELF | `809f06f38d8cb68b33610c42e17b41b301c73d534e157e36d9d1f9ecdb1e15a5` |
| 客体 report.json | `1326540aa06d500dff4a1e3f49ed23965d8905d6c3b2fbfc0b6b09898213586f` |
| 客体串口日志 | `c7644efe52e5a13a8fe97242894b9c4cc84684ab55535de970125e09aa585e01` |
| 宿主 report.json | `11a3bf5422105dfc30c91fda84fa28b7746e42bca541415546787470bbd8f802` |

## Qt 桌面目标编译

用 Qt 6.8.3 的主机生成工具、重新配置的 XOS Widgets 头和 x86_64-elf-g++ 16.2.0
交叉编译本次 `main.cpp`，得到 x86-64 ELF 可重定位目标，SHA-256 为
`ace1733069138ae063a9ce483bda300ef085416e605cf1fdb5a0e0e072d84db0`。
目录中的旧 0.0.2-1103 newlib SDK 与 Qt 静态归档在最小 QCoreApplication 探针
链接时缺少 pthread、clock_gettime 及 nanosleep 等符号。窗口化 showcase 也编成了目标文件，
Notes 在此旧 SDK 的 QtCore/qthread.h 遇到不完整的 std::future<void> 类型。本次未取得 Preview 4
配套的 glibc Widgets v2 kit，Qt 产品 ELF 链接、XPK 安装及真实 Qt 双应用场景
尚待运行。原生夹具与 Qt 目标编译分别记录。

配套产物备齐后，给 glibc builder 传入 `--mu1-demo "$SHOWCASE_ELF"` 和
`--mu1-notes "$NOTES_ELF"`。下列待运行的场景先开窗口化 Aurora showcase，再开
Notes，退出 Notes 后点击桌面并注销。测试收集三个画面、进程身份与资源终值。

```sh
python3 -B tests/mobius_mu1_qt_guest.py --system "$XOS_SYSTEM_BUILD" \
  --session "$MOBIUS_BUILD/mobius_session.elf" --desktop "$MOBIUS_BUILD/mobius.elf" \
  --notes "$NOTES_ELF" --showcase "$SHOWCASE_ELF" --output build/mu1_qt_guest
```

## 验收与下一步

当前发行验收待绑定 Preview 4 glibc SDK 和同版 Widgets kit，构建 XPK 并在 xsh
及 Pumpkin 中运行同一版桌面、Notes 和独立 Qt 应用；再比较首次可交互时间，完成
真实 Qt 产品 20 轮启动/退出和 30 分钟组合运行。Pumpkin 现有验证桌面启动入口还需接入控制器。
真实窗口的正常关闭请求、控制器遭中断的全树清理、服务失联资格和重启恢复范围
依专项契约继续核验。
