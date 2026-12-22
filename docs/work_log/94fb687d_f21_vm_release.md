# 94fb687d · F21 零空闲物理页匿名回收

基线为合入压力归因的 `bd90138b`。运行源码 `349658ad` 的 2542 项构建输入
逐项匹配候选 `6682cf3b`。sys67 的匿名 `decommit` 和 `unmap` 只保留固定
游标和剩余页数。检查阶段不修改映射。发布阶段使用已有 continuation 配额
按批次回收，并在最后更新实时匿名 VMA。跟随正常取消和资源归属规则。
[VM 生命周期契约](../contracts/virtual_memory_areas.md)

默认 x86-64 构建中，DWARF 记录进程结构从 696 字节增加到 736 字节，仍占一个
对象页。提交与保护事务省掉 4096 项地址数组，连续工作区从 23 页降到 15 页。
匿名释放没有额外物理页工作区。普通提交和保护沿用正常分配路径。

## 验证

```sh
python3 tests/foundation_vma_host.py --out build/f21_release_host
python3 tests/foundation_vma_host.py --sanitize --out build/f21_release_host_sanitize
python3 scripts/build.py --output-dir build/f21_vm_release
python3 tests/f21_vm_pressure_guest.py --system build/f21_vm_release \
    --output build/guest_release --require-zero-page-release
python3 scripts/build.py --vm1-probe --output-dir build/f21_vm_release_private
XOS_QMP_TRANSPORT=pipe python3 tests/vm2_pages_acceptance.py \
    --system build/f21_vm_release_private --output build/guest_release_private
```

- 宿主普通与 ASan／UBSan 通过。两个进程的回收交错推进，覆盖隐藏页、pin 拒绝、
  相邻 grant 强制撤销、准备和发布阶段取消，以及精确页数回收。
- 普通镜像复跑 256 MiB 额度组和 64 MiB 物理耗尽组。另一个 64 MiB 启动内，
  `decommit`、`unmap` 各从独立进程观察到的零空闲页恢复到 64 页。释放
  同时保留相邻哨兵，重新提交得到清零页。卸载后全局空闲页、任务、完成项均
  恢复到 `14904/3/1`。旧版 `decommit` 对照得到资源错误。
  [旧版对照](7c35df8a_f21_vm_pressure.md)
- 私有探针镜像 512 MiB 启动通过 9 项，覆盖 4 TiB 稀疏范围、权限访问故障、
  提交准备阶段与发布阶段的任务取消。故障注入全位置扫掠未运行。

| 绑定项 | 普通镜像 | 私有探针镜像 |
|---|---|---|
| 构建 ID | `fe5cb9d6112101f5` | `59f1f41b89e24dc4` |
| 系统清单 SHA-256 | `a0384d1a750bca6c0cfad27a7f0ee4026408e892a9bdb61ab6ffb874ab3563b7` | `62ec419ca8398b4bced7384143fbff278fdc7efcba593cf46c8d0dd2d57112a0` |
| ISO SHA-256 | `7e913078e20deb26a7023e982849eb1cc05bd9b5efc7161b492dcac35029fe7f` | `c4cfc67236eab0603db0a3338bc2cad03861e4486b47affa2f7c5fdcc3f429df` |

每套 2542 项源码与 329 项产物均通过校验。QEMU 11.1.2，单 vCPU，TCG，
512 MiB 稀疏工作盘。同一外置验证目录峰值 `173368 KiB`，QEMU 串行，零容器。
[普通回执、私有回执派生版及可逆 gzip 串口](../reports/f21_vm_release_20261202/manifest.json)
由平铺索引绑定。私有回执派生版仅替换 QEMU 命令中的宿主路径。ECS 参考档的
整机峰值与缓存压力阈值仍待后续验证。
