# 6526ff34 · F20 Files 服务端观测

在基线 `78c772ad1113496bb3fcb904e8f93dca6a393e74` 上，由生产 Files
对象表提供用量和上限，记录准确的容量拒绝来源、延迟清理及 FatFs 缓存状态。
[专项契约](../contracts/files_resource_observation.md)记录样本口径、受控入口和
现有授权边界。后续在已合并的 #490 登记下加上 Files op33、SDK 查询和
Xsh `files-resources`。与其他 F20 模块使用独立工作树，整机基准为 4 vCPU、8 GiB、40 GiB。

## 实测和重现

```sh
PYTHONDONTWRITEBYTECODE=1 python3 tests/f20_files_resource_observation_host.py
PYTHONDONTWRITEBYTECODE=1 python3 tests/f20_files_resource_observation_host.py --descriptor-capacity 512 --sanitize
```

Apple Clang 21.0.0 宿主实跑：默认配置及 FD512 配置各 26 项既有 Files 语义
检查及 5 组生产端观测通过。FD512 轮启用 ASan/UBSan。测试编译实际 Files 和 FatFs，
使用私有 16 MiB 内存盘，替换内核 IPC／控制台边界。覆盖真实 FAT 容量和未知空闲值、
共享打开描述、单会话/全局配额与拒绝分类、清理失败后的真实 slot 留存与重试、FAT
空间不足应答、诊断输出边界和饱和计数。交叉 GCC 16.2.0 用 freestanding C++20、
`-Wall -Wextra -Werror -Wconversion -Wshadow -fsyntax-only` 检查常规生产、
隔离探针模式及客体夹具，均通过。宿主首轮稀疏检出缺少已有块后端头，补齐后发现
宿主 Mach-O 不能链接 SDK 选用的弱控制台 hook；诊断最终直接走原有受控 fd 1
写入系统调用，两轮宿主检查复跑通过。

```sh
python3 scripts/build.py --output-dir build/f20_files --files-uncertain-probe
python3 tests/f20_files_resource_observation_guest.py --system build/f20_files --output build/f20_files_guest
```

客体运行器使用普通 SDK 的既有 Files 客户端，在隔离镜像占满一会话的真实句柄、
确认拒绝分类、关闭后确认对象回收，并分别校验系统和探针绑定。ECS 和跨服务统一采样仍单独跟踪。


生产读出附加测试从真实 Files 请求入口和客户端 SDK 验证 bootstrap 双端点、权限和
响应解析。宿主 Mach-O 的链接步骤需要提供 SDK 的可选 libc 会话 hooks，夹具补齐
这些边界后复跑。测试先按 FatFs 的现有入口建立空闲簇缓存，再读取资源快照，另验
未填缓存的报告。客体运行器支持普通和隔离诊断配置。它在非特权工作进程占满句柄
时从 Xsh 采样，并在关闭后复验恢复。


## Files op33 真客体回执

在源码 `92c2aae4642697e5067080a108b2a226f8e2671c` 上，用 GCC 16.2.0、
Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2 运行上列两条客体命令。
系统构建为 `2e1a3a2e17e7ab2b`，系统清单摘要
`e98397e523e3929e5fd09811075717de3c1a9d5d2ade828abd66fb39b8947501`，
SDK 清单摘要 `b9f8f118c22360cc8d39469229bd9bfd52c4c93bd3ba374aafa89b77ad26c441`。
ISO 摘要 `6ccdd3aa9d6513777f2d822d5b380b31b790a63fe1b445b120a2d6a60e852607`，
工作进程 ELF 摘要 `b5c07c7eabbfd4f46bac39af75a166940dc91a99f761cfb47f59ab4d419fae82`，
运行报告摘要 `ad939e97d8df1d931ab4f02d4544a7ab9832a42dc7ec2334bbde867c537b85ed`。

- 非特权工作进程收到 access_denied，SDK 输出哨兵不变；工作进程随后退出 0。
- Xsh 读到真实 Files 会话、句柄、描述和对象从 (2, 0, 0, 0) 到
  (3, 256, 256, 0)，随后回到 (2, 0, 0, 0)。其构建上限始终为 (64, 16384, 1024, 256)。
- 同一客体诊断峰值记录最忙会话 256 个句柄。超额 open 只增加单会话句柄拒绝计数，
  关闭后描述和句柄均回收。超大 staging 只增加一次 no-space，卷缓存报告与释放门成立
  后的一簇分配一致。
- 默认配置和 FD512 ASan/UBSan 宿主复验分别通过 26 项原语义和六组观测检查。
  freestanding 严格语法检查通过常规和隔离服务、SDK 与客体夹具。
  本轮外置验收峰值 105800 KiB，稀疏工作树 1.3 MiB，未使用容器。
