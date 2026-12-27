# 19f5bbcd glibc replace receipts

2026-12-27，基线 `ad6aca116ad0f391fa8a2eff0ac91d9ebc9149ba`。

## Notes 保存失败与修正

[Preview 4 实测](0a6bbb5d_mobius_mu1_preview_4_product_qualification.md)中，
[Notes](../../src/ports/qt6/editor/safe_file.hpp) 覆盖已有文件时报告
`Cannot stage save (-7)`。旧版 glibc 要求三个操作的成功回执计数均为零，
接受首个非空暂存请求的 [Files](../../src/user/services/files.cpp) 则返回总长度。
会话因拒绝合法回执而中止，原生 SDK 收到 I/O 错误。

[会话校验](../../src/ports/glibc/sysdeps/xos/xos_file_session.c) 沿用 Files v2
格式，保持成功回执的 handle、flags、reserved、name_length、length 均为零。

| 操作 | 成功回执 value 的约束 |
| --- | --- |
| replace_begin | 等于请求总长，至多 `0xfffffffe` |
| replace_chunk | 恰为 offset 加本段长度。先核对请求数据区容量与减法上界，避免回绕 |
| replace_commit | 至多 `0xfffffffe`。提交请求不带总长，完整性由 Files 在发布前核对，Notes 随后逐字节读回 |
| replace_abort | 继续要求零 |

服务可在短写错误中报告已写进度，客户端保留错误映射和取消能力。
畸形成功回执仍使会话失效。公共 ABI、会话移交布局及冻结版本保持原状。

## 宿主复验

macOS arm64，Apple Clang 21.0.0，Python 3.12.15。执行
[专用测试](../../tests/glibc_replace_receipts_host.py) 和
[夹具](../../tests/fixtures/glibc_g3/replace_receipts.cpp)：

```sh
python3 -B tests/glibc_replace_receipts_host.py
python3 -B tests/glibc_replace_receipts_host.py --sanitize
```

两次均通过。测试使用生产 SDK、glibc 共享文件会话及 FD 运行时、Files、
FatFs 和独立 16 MiB FAT16 内存盘。宿主夹具代替内核 IPC 与进程身份，
终端路由若被调用即失败。静态链接测试程序和临时盘随运行清理。

- 创建并覆盖 `/note.txt`，分两段写入 3800 + 3 字节，提交前后各 sync 一次，
  经 glibc 重开并核对所有字节及 EOF。
- 未写满即提交、短写返回空间不足，两次均取消并核对原文件。随后完成
  1 MiB 编辑器上限、空文档和再次保存。
- 13 种畸形成功回执分别使用独立会话，覆盖错误累计量、长度越界、整数回绕、
  控制字段与载荷。每个会话均返回 EIO，后续调用没有重发。
- 对照基线的 `xos_file_session.c`（Git blob
  `beea6f5d3a3da228b75f5e372f874b68911ad2fa`），同一宿主流程在第一个非空
  `begin_replace` 断言失败。单独注入 3803 字节合法回执时，旧版对操作 9、10、11
  分别返回 EIO，新版均成功。

修正后会话源码 SHA-256 为
`ada5c38aefe7e599061ca7297c913baf6f7f0ea18255d7a0147159be7aade827`。
普通与 ASan/UBSan 测试的三行标准输出 SHA-256 均为
`0927d7abb051d92a84294b07e673f1391d2986c3884b29c1fdfcc1e17ecf404b`。

## 客体交接

本组未运行 Qt 窗口与 QEMU。集成组需用新 glibc SDK 重链 Notes，执行
[`qt6_widgets_acceptance.py --case interactive`](../../tests/qt6_widgets_acceptance.py)，
复核 Ctrl+S、重开、换行样例及资源恢复。
