# 870c7ee9 · F22 VMA 事务工作区

基线 `f6530a02`，运行源码 `fc364c58`。匿名 commit/protect 用现有共享 VMA 暂存
区做只读预检，完成 PTE 发布后把已预检的变更应用到匿名区间，保留同一进程中的
非匿名所有者及撤销。页归属或 pin 检查仍在片段准入之前。取消、回滚、
`PROT_NONE` 保存已提交页和 sys67 接口沿用原语义。
[统一 VMA 契约](../contracts/virtual_memory_areas.md)

默认配置下，提交与保护事务从 57,424 字节降到 32,840 字节，连续物理工作区从
15 页降到 9 页。默认 `256/512` 与扩展 `512/1024` 镜像的 DWARF 都报告
32,840 字节。每个进程的常驻 VMA 上限照各自构建配置确定。

## 验证

```sh
python3 tests/foundation_vma_host.py --out build/f22_vma_lifecycle
python3 tests/foundation_vma_host.py --sanitize --out build/f22_vma_lifecycle_san
python3 tests/foundation_vma_capacity_host.py --output build/f22_capacity_x86
python3 scripts/build.py --output-dir build/f22_stock
python3 tests/foundation_vma_capacity_guest.py --system build/f22_stock \
    --output build/f22_stock_capacity
python3 tests/f21_vm_pressure_guest.py --system build/f22_stock \
    --output build/f22_stock_pressure --require-zero-page-release
python3 scripts/build.py --vm1-probe --vma-anonymous-capacity 512 \
    --vma-other-capacity 1024 --output-dir build/f22_expanded
python3 tests/foundation_vma_capacity_guest.py --system build/f22_expanded \
    --output build/f22_expanded_capacity
XOS_QMP_TRANSPORT=pipe python3 tests/vm2_pages_acceptance.py \
    --system build/f22_expanded --output build/f22_expanded_pages
```

- 宿主 VMA 生命周期普通及 ASan／UBSan 通过。容量夹具使用 Apple Clang 以
  x86-64 目标运行，`32/32`、`256/512`、`512/1024`、`4096/4096` 四种配置各
  通过普通及 ASan／UBSan 检查，共 192,000 次差分操作。宿主汇总套件后来在
  依赖 Linux `memfd_create` 和 `MAP_FIXED_NOREPLACE` 的 COW 子项停止。
- 默认与扩展镜像通过真实容量、旧/新查询、只读输出范围和事务复用/回收。默认
  镜像复跑进程树预算、真实耗尽和零页回收。扩展私有探针镜像通过 9 项，含
  4 TiB 稀疏映射、权限故障以及取消回收。故障注入全位置扫掠未运行。

| 绑定项 | 默认 | 扩展私有探针 |
|---|---|---|
| 构建 ID | `3b4268f9a3efa146` | `8bf4cb0a3ffa7d43` |
| 系统清单 SHA-256 | `95fbbb49593f505ea2c34ed21292366562d48177c1131fca6ebc8e6ee8e9a6bb` | `4b5760caad714d5630d40ebbd3645840e38182122abbb2298b0b7703982b0e8e` |
| ISO SHA-256 | `26fedcfcb708926d64d5868dfd83f8136422446d34f4f3e63c7cc766ff270812` | `395fae5ae8eb0bccab2629214c0ce0702af928e7a6e766d289f773cb3d76dda1` |

QEMU 11.1.2，单 vCPU，TCG，512 MiB 稀疏工作盘。两套各 2542 项构建输入和
329 项产物均通过绑定验证。此模块外置验证峰值 `185596 KiB`，QEMU 串行，零容器。
[客体回执及可逆 gzip 串口](../reports/f22_vma_metadata_20261202/manifest.json) 使用
平铺索引。带宿主命令路径的回执发布派生版。文件按需映射和 ECS 整机尚未验收。
