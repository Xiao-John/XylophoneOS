# F21 · 连续页分配跳过占用区间

连续页分配复用单页查找的位图字扫描。候选块遇到占用页后，按位图跳过整段
连续占用页，再计算下一处符合对齐要求的起点。起点必须留下足够空间容纳整块。
同一内存区段内的首次适配顺序、DMA32 边界、清零和引用计数语义保持原样。
见[物理内存契约](../contracts/physical_memory.md)。

宿主夹具的低地址区有 1792 个受管理页，全部被内核和元数据保留，4 GiB 以上
仍有 128 个空闲页。在同一夹具中，4 页 DMA32 请求均返回资源不足，位图读取
从 1789 次降到 29 次。夹具还验证跳过被占用的首个对齐块、选择第二个对齐块
以及精确归还引用。

```sh
python3 tests/foundation_memory_host.py --out /tmp/xos-f21-contiguous-host
python3 tests/foundation_memory_host.py --sanitize --out /tmp/xos-f21-contiguous-ubsan
python3 tests/foundation_vma_host.py --out /tmp/xos-f21-contiguous-vma
```

客体 DMA 分配和时延测量待验证。
