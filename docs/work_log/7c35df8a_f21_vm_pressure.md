# 7c35df8a · F21 VM2 内存压力归因

基线 `9ec7a6e1`，完整运行源码 `dbc2d22b`。VM2 保留 sys67 的资源错误和
失败顺序，在 Xsh 开启 `trace on` 后输出一次失败归因。页表分配失败从失败点
取样，避免把失败后清出的页误判为失败时可用。进程树域 ID 来自原准入检查，
包含准备阶段已计入的页。原因见[物理内存契约](../contracts/physical_memory.md)。

## 验证

```sh
python3 tests/foundation_vma_host.py --out build/f21_host
python3 tests/foundation_vma_host.py --sanitize --out build/f21_host_sanitize
python3 scripts/build.py --output-dir build/f21_vm_pressure
python3 tests/f21_vm_pressure_guest.py --system build/f21_vm_pressure --output build/f21_guest
```

宿主普通及 ASan／UBSan 通过。页表夹具受控地在分配两个中间页表后失败，失败点
比事前少两页，调用返回前精确释放两页。取消、grant 撤销和匿名预留的已有回归通过。

普通 ISO 双轮本机 QEMU 11.1.2 验证一致，单 vCPU、TCG、512 MiB 稀疏工作盘。
挂载盘只有该次构建的 SDK 所链接的探针。以下状态从同次运行的 2542 项源码与
329 项产物验证前后取得。

| 项目 | 拒绝现场 | 回滚与恢复 |
|---|---|---|
| 256 MiB 额度组 | `tree_budget` 域 1，空闲 63920 页 | 空闲／持有回到 `63945/40`，提交 2 页后持有 42 页 |
| 64 MiB 物理组 | `physical_data`，空闲 0 页，域 0。独立客户在压力期间采到 512 页 | 回到 `512/14287`，已有数据保留，收缩堆后重试成功，进程与完成项回到各自基线 |

用 `--require-zero-page-release` 追加旧路径反例。空闲页为零时独立进程完成取样，
同一工作者的 64 页 `decommit` 因连续事务工作区失败并返回 `-4`。这份反例
停在第一项失败。后续回收 PR 验证零页下的 `decommit` 与 `unmap`。

| 绑定项 | 值 |
|---|---|
| 构建 ID | `352b3d665920f6f7` |
| 系统清单 SHA-256 | `6901036b49ab61472eebdcab822c30867d84f898db2de7e446ebce39ba9d222f` |
| ISO SHA-256 | `a47e39ecf13cc93df8f2aa263dd3506724cd38f65c260908bc7da0e062f1c1c8` |
| 探针 ELF SHA-256 | `be8903e1e2f804ecaa672b04400f8d8c9b0b3561e682808b7127416c1ee6e463` |
| 宿主构建与测试占用峰值 | `112124 KiB`，串行 QEMU，零容器 |

[原始 JSON 和可逆 gzip 串口](../reports/f21_vm_pressure_20261202/manifest.json)
由平铺索引绑定。ECS 参考档的整机混跑与峰值待单独验收。
