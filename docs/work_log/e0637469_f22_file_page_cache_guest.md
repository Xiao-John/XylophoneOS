# e0637469 · F22 Files 页缓存客体验收

`tests/f22_file_page_cache_guest.py` 在普通原生安装 ISO 上启动 Xsh。工作盘安装系统构建产出的页提供者，探针通过 `spawn-command` 继承 Xsh 的构造权限。权限负例经 `spawn-file` 启动。提供者通过系统清单绑定的 ELF 摘要和长度准入。

| 场景 | 客体断言 |
| --- | --- |
| `keys` | 后一段映射冲突时撤销已成功的前一段，随后同址重试。四段初始零驻留。相同 lease、偏移和长度命中，短切片和不同 inode 分别缺页。检验真实 EOF 及底层仍有数据的切片尾页。原路径改名并替换后继续读取已保留的 inode。解除独立 lease 立即回收它的端点、pin 和缓存，其他两段保持可读。 |
| `fifo` | 依次触发九个不同页，在八页容量下确认最近填充页命中、最早填充页重新读取，以及已供应到消费者的私有页保持可读。 |
| `lost_provider` | 保留同一消费者运行，终止页提供者并采样端点和 pin 的回收。已驻留页继续可读，冷页产生原始 vector 14。 |
| `wrong_helper`、`no_create` | 预期的镜像摘要与构造权限拒绝，保留现有 VMA 和资源状态。 |

每项比较前后的物理页、任务、完成项、IPC 池使用和 Files 占用，活跃阶段核对页提供者的端点、等待集与去重后的 pin 数。报告包含缓存的命中、缺失、填充、淘汰和驻留数，绑定系统与 SDK 清单、ISO、帮助程序、探针、文件输入、工作盘起始字节和验收源码。客体使用独立的 16 MiB FAT16 工作盘。

```sh
python3 tests/f22_file_page_cache_guest.py --system "$XOS_SYSTEM" \
  --system-source "$XOS_SOURCE_SNAPSHOT" --output "$XOS_REPORT_DIR"
```

## 普通客体结果

源码 `a5d764de` 的原生构建 ID 为 `d260f63ec16284e4`。构建后逐项核对系统清单与
已提交源码。系统清单 SHA-256 为 `2df3676751667cc291f86b935ec09b01609a505d19dc62f3b5153b3d3029a118`，
SDK 清单为 `1aa5cff0e73b6dbf01966b8abf85ec8bb976439c8851762b95e6fe26fd6c8501`，
ISO 为 `b9bbe89dab1625b7743e0a3e6e88ff5ecb1270407cd7287dd43c8086586f40ae`。

五个场景均通过。相同范围共享一次填充，短切片与不同 inode 得到独立数据。解除另一
租约时提供者缓存从四页降到三页。同一源的第九个不同页触发一次淘汰，重新访问被淘汰
页后二次淘汰，驻留一直至多八页。提供者退出后已驻留页仍能读取，冷页产生 vector 14。
每项的空闲物理页、任务与完成项均回到 `(129545, 2, 0)`，IPC 池和 Files 资源也回到
各自初始值。

同一 ISO 复跑了单段、独立多段原生 pager，Files 内容 pin 与整页读取，以及 F20
Files 会话资源观测。四次回归均通过。

夹具通过 GCC 16.2.0 目标 C++ 语法检查，运行器通过 Python 3.12.15 语法检查。验收在
本机串行 QEMU 客体运行，使用 1 vCPU、512 MiB RAM、16 MiB FAT16 工作盘和零容器。
[验收清单和串口](../reports/f22_files_page_cache_20261202/manifest.json)
