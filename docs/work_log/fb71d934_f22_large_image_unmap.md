# fb71d934 · F22 大映像整段回收

公开基线 `a1cdc644`。定向运行源码 `458969a7`，与公开基线展开的候选 `ecc04392`
构建输入逐字节一致。sys67 的 unmap 按当前单进程页上限处理映射叶项，仍按现有
续体配额扫描、预检和发布。commit、protect、decommit 继续限制在 4096 页。
SDK 和 rtld 的旧内核回退留在原处。现有 wire 和错误布局保持。
[匿名 VM 契约](../contracts/anonymous_vm.md)

## 验证

```sh
python3 scripts/build.py --output-dir build/f22_unmap_stock
python3 tests/glibc_d1_native_image_map_guest.py --system build/f22_unmap_stock \
    --output build/f22_unmap_d1
python3 scripts/build.py --vm1-probe --output-dir build/f22_unmap_private
XOS_QMP_TRANSPORT=pipe python3 tests/vm2_pages_acceptance.py \
    --system build/f22_unmap_private --output build/f22_unmap_pages
```

- 普通镜像实际通过 D1 原生 SDK 路径装载两个带大 BSS 的 DSO。将首个映像的
  4104 页合并成一个匿名连续区间，填满 256 个 VMA 片段后，分批 decommit 的
  第一批因片段额度失败且完全回滚。正常 release_image 一次释放整段，原地址复用，
  第二个映像仍保有原数据。退出后空闲页、任务、完成项回到 `129473/3/1`。
- 私有 VM2 探针通过 10 项。4097 页整段 unmap 与同址重用通过，其他范围页数
  超限操作拒绝，4 TiB 稀疏映射、权限故障和取消回归通过。全位置故障注入、
  65536 页上限实测、完整 glibc rtld 组合和实际 ECS 未运行。
- 旧规则对照 `004a3ee1` 仅替换 unmap 实现文件为此前版本，保留相同验收夹具。
  观察到整段 unmap 返回 `transaction_limit`，SDK 回退的分批 decommit 返回
  `regions`，探针以退出码 1 报告大映像释放失败。故障点仍有 121181 个空闲页。

| 绑定项 | 普通 | 私有探针 | 旧规则对照 |
|---|---|---|---|
| 构建 ID | `7aac8ed3823d36e6` | `60090d6ec6b63de7` | `e9684aec3ea15837` |
| 系统清单 SHA-256 | `0a9bbc27f1a42b9032e7a8291b580eb911bc841309eb77031f596f64c09a6d95` | `9727258eabc47147b3d7b93b726ed4a6d3b0277a5ee7f01713f613b1fc2bd5d0` | `f6af2a2c7d06c801840ed32fe52ce245c35657122a18ede6199b4f324e77fb4d` |
| ISO SHA-256 | `f2de63cbc9b639b219737b59dc88ff1b64c35c08218af9c1d890bd2f24afd6d9` | `6014619fa6dc7ab7d12f5463e4eae66cf8e91f55cf5e614c83350f920371f2c3` | `8a367268649d7b3f59ce1fd89ee44e19a150d258c975620c846cb8b756d7d444` |

QEMU 11.1.2，单 vCPU，TCG，512 MiB 稀疏工作盘。每套 2542 项构建输入与
329 项产物通过绑定。外置验证目录实际采样峰值 `271092 KiB`，仍为串行 QEMU，
零容器。[路径规范化回执及可逆 gzip 串口](../reports/f22_large_unmap_20261202/manifest.json)
应用平铺索引。
