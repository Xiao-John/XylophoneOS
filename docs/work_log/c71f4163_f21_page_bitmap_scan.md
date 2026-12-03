# F21 · 单页分配的物理范围与位图扫描

基线 `e98110f`。单页分配把物理地址上下界转换为密集页号，再按位图字查找，
保留原有提示位置和回绕顺序。固件空洞内的请求直接返回资源不足，范围外的空闲页
不会参与分配。分配仍在返回前清零，连续分配和 DMA32 规则沿用现有实现。
见[物理内存契约](../contracts/physical_memory.md)。

生产分配器的宿主夹具包含低地址和 4 GiB 两个区段。128 个占用页覆盖三个
位图字，其边界外仍有空闲页。原实现在区间已满和整段固件空洞两项各读取
901 次位图。候选分别读取 3 次和 0 次，失败保留输出，回收恢复到原空闲页数。
该计数记录搜索工作量。

```sh
python3 tests/foundation_memory_host.py --out /tmp/xos-f21-scan-host
python3 tests/foundation_memory_host.py --sanitize --out /tmp/xos-f21-scan-ubsan
python3 tests/foundation_vma_host.py --out /tmp/xos-f21-scan-vma
```

普通宿主和 UBSan 的物理内存与直接映射夹具均通过，VMA 压力回滚和零空闲页
回收回归也通过。客体高地址自检、ECS 混跑和时延测量待验收。
