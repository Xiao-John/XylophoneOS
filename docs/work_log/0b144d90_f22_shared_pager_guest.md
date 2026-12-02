# 0b144d90 · F22 不可变共享文件页客体验收

普通 Xsh 以 `spawn-file` 启动一个页提供者和两个消费者。三个进程拥有独立身份。提供者通过 Files 内容 pin 获得同一个 37 字节尾页，创建一份不可变 grant，消费者在不同虚拟地址分别触发读取，核对两个页的有效内容与补零。旧 op8 对照只接受复制式供页。两个消费者均核验零初始驻留、首触新增一页与解除映射回收。

| 场景 | 断言 |
| --- | --- |
| `shared` | 同一个 token 拒绝可写来源、已释放句柄、外部创建者的只读 grant 与越界页号，合法供页后 token 失效。原始 grant 释放后两份映射保持可读，逐一解除后归还对应端点与驻留引用。 |
| `legacy` | 旧 op8 绑定拒绝 action 29，同一 token 可用 action 28 完成复制。对照使用相同文件、授权准备及逻辑映射顺序。 |
| `loss` | 关闭原始 grant 后终止提供者，双端点和内容 pin 回收。两个现驻留页保持可读，独立的冷页读取结束为原缺页。 |
| `permissions` | 对已驻留页执行写入与取指，引发预期 vector 14。串口轨迹核对 CR2 和 RIP。 |
| `quota` | 独立进程预算正好容纳一个共享驻留页。物理内存仍有余量时，第二个共享供页返回额度错误。同一 token 可明确终止缺页，另一消费者继续读取。 |

每个场景退出后，物理空闲页、任务、进程完成项、IPC 池和 Files 占用必须回到该场景的开始值。两个代码路径可用已有 VM1/COW1 测试镜像额外核对全局唯一用户页数。先在各自 VMA 旁准备页表锚点，再由独立 IPC 控制先后触页，测量间不使用磁盘同步。测试探针只读聚合计数，不读取或输出物理页帧号。

私有观测阶段为基线、建立 grant、A 首触、B 首触、释放 grant、A 解除与 B 解除。预期差值分别为 `0, 1, 1, 1, 1, 1, 0`（共享）和 `0, 1, 2, 3, 2, 1, 0`（复制）。普通系统单独运行五个功能场景。

```sh
python3 tests/f22_shared_pager_guest.py --system "$XOS_SYSTEM" \
  --system-source "$XOS_SOURCE_SNAPSHOT" --output "$XOS_REPORT_DIR"
python3 tests/f22_shared_pager_guest.py --system "$XOS_COW1_SYSTEM" --private-probe \
  --system-source "$XOS_SOURCE_SNAPSHOT" --output "$XOS_PROBE_REPORT_DIR"
```

原生夹具通过 GCC 16.2.0 目标语法检查，Python 3.12.15 语法检查通过。实际系统、SDK、ISO、夹具、文件和串口证据见对应运行目录的报告与日志。
