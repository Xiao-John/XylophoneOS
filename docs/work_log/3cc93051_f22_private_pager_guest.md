# 3cc93051 · F22 文件页私有 COW 客体验收

普通 Xsh 通过 `spawn-file` 启动独立的 Files 页提供者和两个消费者。两个消费者在不同虚拟地址映射同一个有效文件范围，核对初始零驻留、各自逻辑页数和退出回收。页尾有 37 个文件字节，余下字节清零。

| 场景 | 客体断言 |
| --- | --- |
| `cold` | 直接 CPU store 首触冷页。经过 action 29 供页后写入触发 COW，另一消费者仍读取原内容。 |
| `cold_copy` | action 28 复制供页也可完成冷页首写。本地副本保持独立。 |
| `split` | 两个消费者先共享同一 grant。A 首写后 B 读回原内容。释放 grant 并终止提供者后，B 仍可写热页，随后冷页 store 触发原缺页。之后 A 再核验其修改与其他字节，两个消费者各自读取 Files 验证文件长度与内容。 |
| `readonly` | op10 对已驻留页的写入仍触发 vector 14，另一消费者继续读取。 |
| `copyout` | 横跨热、冷文件页的管道 copyout 返回地址错误，保留字节与管道数据。两页都驻留后重试成功，B 的原始页和文件内容保持原样。 |
| `pressure` | 64 MiB 普通客体中保留一个物理空闲页。横跨两个共享页的 copyout 无法备齐替换页，回滚后仍空闲一页，原字节和管道数据完整。释放压力后同一批字节重试成功。 |

验收记录各阶段的 IPC 端点、grant 及其 backing、Files pin 和任务数，退出后精确比较空闲物理页、任务、完成项与服务占用。独立 VM1/COW1 客体可读取既有聚合计数。`split` 的初值、grant、A 与 B 读、A 写、B 观察及释放 grant 七阶段预期唯一页差值为 `0, 1, 1, 1, 2, 2, 2`。跨页 copyout 预期为 `0, 2, 2, 2, 4, 4, 4`。每次测量使用相邻的页表锚点与进程间控制消息，报告只保存聚合页数。

```sh
python3 tests/f22_private_pager_guest.py --system "$XOS_SYSTEM" \
  --system-source "$XOS_SOURCE_SNAPSHOT" --output "$XOS_REPORT_DIR"
python3 tests/f22_private_pager_guest.py --system "$XOS_SYSTEM" --pressure \
  --system-source "$XOS_SOURCE_SNAPSHOT" --output "$XOS_PRESSURE_REPORT_DIR"
python3 tests/f22_private_pager_guest.py --system "$XOS_COW1_SYSTEM" --private-probe \
  --system-source "$XOS_SOURCE_SNAPSHOT" --output "$XOS_PROBE_REPORT_DIR"
```

## 实测结果

从提交 `4710bf3a` 的独立源码快照构建普通和诊断镜像，两份清单各核对 2569 项源码。
普通构建 `184bd4f17d33c83c` 的五项用例通过，每项结束均回到 `(129545, 2, 0)`，
分别为物理空闲页、任务及完成项。IPC 和 Files 用量同步回到各自基线。

VM1/COW1 构建 `19118d490c29c4ba` 的三项诊断通过。首写、分离及跨页 copyout 的
唯一页增量分别为 `0,1,2,2,2,2,2`、`0,1,1,1,2,2,2` 和 `0,2,2,2,4,4,4`。
64 MiB 压力客体的失败前后均剩一页。管道数据恢复可读，结束时回到 `(14976, 2, 0)`。
宿主抽取的生产页表路径在 ASan/UBSan 下也通过跨页回滚和独占页原址写入。
同一源码的镜像复验不可变共享、匿名按需清零、既有 COW1 页表和进程 fork 四组客体，
均通过。

夹具通过目标 GCC 16.2.0 语法检查，运行器通过 Python 3.12.15 语法检查。
[报告和串口证据](../reports/f22_private_pager_cow_20261202/manifest.json)
