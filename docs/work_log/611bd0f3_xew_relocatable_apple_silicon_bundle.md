<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW relocatable Apple Silicon bundle

2026-12-27，`codex/xew_apple_silicon`，起点 `5a074997`，包含
[AArch64 抢占修复](6b608a78_aarch64_el0_indirect_branch_preemption.md)后的客体。
[用户操作](../../tools/xew_macos/README.md#使用独立包) ·
[初始盘协议](../contracts/apple_virtualization.md#首次创建工作盘) ·
[实机回执](../reports/xew_package/README.md)

## 独立运行

`make package_xew` 先构建已签名的宿主、Apple 专用 ESP 和配对 SDK，
再由 `scripts/package_xew.py` 核对源文件、产物、工具、权限及 SDK 身份。
包中按固定顺序写入预期文件和 Unix 模式，登记每个成员的摘要。
打包后重新打开临时 ZIP 检查文件名、模式及内容，成功后才替换本地输出。
包内有示例源码、两个 ELF、XOS 许可、历史授权、例外清单和 FatFs 声明。

直接分发稀疏工作盘原件会使普通解压工具为长段零字节实际分配空间。
打包器确认原盘 2 MiB 后全为零，保存前缀及其 SHA-256。
Swift 的 `work_template` 为原盘和种子分别选择稀疏复制与写前缀后扩展，
由 `managed_instance` 在实例目录一次性发布前完成。已有工作盘直接复用。

## 本轮验证

```sh
make smoke_xew
python3 scripts/license_audit.py --repository-only
python3 tests/report_manifest_check.py
python3 tests/check_public_evidence_paths.py --index --base b2b578c5
git diff --cached --check
```

Apple Silicon，macOS 27.3（26C62），Swift 6.4.4，macOS SDK 27.3，
Python 3.12.15。Apple 客体为 `114787866495cdef`。ZIP 共 102 个文件、975,323 字节，
SHA-256 为 `7611d16e21a67f1dc85c703a6558ef784399eb5b9ffd1f0dc5fb6f28d8c2a277`。
同一组成品重复打包逐字节一致。产物采用本地 ad hoc 签名，本轮没有执行 Developer ID
公证、远端发布或其他 macOS 版本的资格验证。Swift 链接有两条本机 CommandLineTools
搜索目录警告。

宿主四组夹具、Apple SDK 六项、真实 VZ 的 27 组回归和独立包六组检查通过。
`tests/xew_package_smoke.py` 使用系统 `ditto` 解包，在其他目录从包内 SDK 编译、
导入、执行、同步停机、冷启动导出，移动安装目录后再用交互 Xsh 读回。
512 MiB 工作盘首次实占 2 MiB，逐字节复原。另在干净的 zsh 环境中把解压目录
放入 PATH，从不同工作目录传递中文和空参数，执行 demo 收到 42，含空格和中文的
本地相对路径完成导入、同步停机和冷启动导出，逐字节一致。

最初的客体 `9b40b19ae8fe217f` 曾在复跑时终止 Files。定向复现、修复与独立
QEMU virt 原生和固件回归见[抢占记录](6b608a78_aarch64_el0_indirect_branch_preemption.md)。
上述 ZIP 绑定重新构建并重新验收的客体。本轮未重跑 PC 安装组合。

仓库许可检查覆盖 2680 个受跟踪源码文件。四个 XEW 证据目录的平铺清单通过。
全仓清单仍有 19 份旧格式错误，错误数组与上轮相同，每份清单都与基线
`b2b578c5` 对应文件的字节一致。公开路径增量检查为 PUBLIC_READY，两处
DOUBTFUL 均为常驻服务及其测试按当前 uid 和机器文件身份生成的本机控制路径。

下一步可在另一台 Apple Silicon Mac 上用同一份 ZIP 复核首次启动、常驻停止和
重启读回。当前 v1 仍为单核、串口交互、命令及有限文件交换，网络和图形尚待接入。
