# 39d20ab8 · F20 同客体资源观测

[联合验收入口](../../tests/f20_combined_resource_guest.py)在同一台 XOS 客体内
使用 Xsh 的 `files-resources`、`ipc-info`、`net-info` 和
`interactium-resources`。它复用各模块已绑定到普通 SDK 的本地探针，先确认
Net2 和 Mobius 的明确不可用状态，再启动服务确认连接数和 drawable 数真实为零。
随后保持活动网络连接和窗口，同时让另两个进程占满一个 Files 会话的句柄并
持有 IPC 通知、等待集、grant 和映射。逐项核对实际用量、首个拒绝的范围、
退出回收，最后关闭并回收服务。保留每次采样值及按样本计算的最大值。

## 重现入口

先合入四项 F20 生产模块，使用锁定的 lwIP 2.2.1 来源构建普通系统。
`XOS_LWIP_SOURCE_ARCHIVE` 指向已经校验的本地源码压缩包。

```sh
python3 scripts/build.py --output-dir build/f20_combined
python3 tests/f20_combined_resource_guest.py --system build/f20_combined --output build/f20_combined_guest
```

回执绑定系统、SDK、镜像、本地输入和各测试 ELF 摘要。采样顺序、真实
QEMU 内存/CPU/工作盘以及显式缺失的字段分别入报告。4 vCPU、8 GiB、
40 GiB 是 ECS 参考环境，仓库现行本机 QEMU 配置仅提供本地联合资格。

## 组合候选运行

以上命令已在本地组合候选 `d21559cc55ed3ecbaf313f81137da68b003b6418` 实跑。
该候选含 Net2 主线 `959b1a96` 与 IPC `f13de655`、Files `08b715ad`、
Mobius `b7f72da1` 的实现，解决了三条 ABI 记录和 Xsh 命令表的相邻改动。
GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02 和 QEMU 11.1.2。
本机 TCG `pc-i440fx-10.0` 使用 1 vCPU、512 MiB RAM 和标称 512 MiB FAT32
工作盘。工作盘前后实占 1474560、1523712 字节。外置运行目录峰值 117396 KiB。
无容器。宿主解析检查通过缺失、零、格式错误范围以及按样本峰值的目标场景。

系统构建 ID 为 `be6629e40dad103d`。系统清单 SHA-256 为
`8b2200da5069f13a38517566cc9ca4490ef17d8f7cd4b81d084c3685c7e7bc90`，
SDK 清单为 `090af7ef9c03e66e2855fe1e2f9220ce657a36ee5e2f9200fede3c11166a1546`，
ISO 为 `edf12864f73a2077365deef5a2319d55d3e3df23e9af1372cdfd50a049c2641f`。
运行报告为 `b7a6aefb99b022338da5ea303150baaf7670d31554b14962d35ddd46114fcaf7`。

| 观测阶段 | Files 会话／句柄／描述 | IPC 通知／等待集／grant／映射 | Net2 会话／连接 | Mobius 会话／窗口／drawable |
|---|---|---|---|---|
| 可选服务尚未启动 | 1／0／0 | 0／0／0／0 | 不可用 | 不可用 |
| 两个服务启动 | 3／0／0 | 0／0／0／0 | 1／0 | 0／0／0 |
| 两个服务的客户工作中 | 5／0／0 | 0／0／0／0 | 2／2 | 1／8／8 |
| Files 拒绝超额句柄且 IPC 工作者在线 | 7／256／256 | 1／1／1／1 | 2／2 | 1／8／8 |
| Files 与 IPC 工作者已回收 | 5／0／0 | 0／0／0／0 | 2／2 | 1／8／8 |
| 两个服务的客户已回收 | 3／0／0 | 0／0／0／0 | 1／0 | 0／0／0 |
| 可选服务已关闭 | 1／0／0 | 0／0／0／0 | 不可用 | 不可用 |

在压力样本中第 257 个同会话 open 返回 full。全局 open-description 池同期还剩
768 个可用表项。IPC 工作者持有一页 grant backing 和一页映射；二者随后回零。
Mobius 客户关闭后 drawable 数回零，owner 尚有一个旧授权记录。Net2 的活动连接
归零后仍可读到一个查询会话。关闭两个服务后再次明确报告不可用。启动与回收末尾
的全局空闲页、任务和完成项均为 (129540, 2, 0)。表内的峰值是七次逐服务采样
中的最大观测值，各提供者各自采样；Net2 基础信息响应没有采样时刻。
实际 ECS 上的联合验收仍待执行。

## 已合并模块的主线复跑

四个生产模块分别通过 [Net2 #492](https://github.com/Xiao-John/XylophoneOS/pull/492)、
[IPC #493](https://github.com/Xiao-John/XylophoneOS/pull/493)、
[Files #494](https://github.com/Xiao-John/XylophoneOS/pull/494) 和
[Mobius #495](https://github.com/Xiao-John/XylophoneOS/pull/495) 合入。
本次执行源 `a60b69ae5c3ce84535f05f932f77f0ca3e349cbe` 基于公开主线
`3bc70106620cea04db10c9f844faebf8bf213b8d`，带联合探针和工作记录。
与组合候选核对了 `Makefile VERSION LICENSE NOTICE licenses src scripts tests config`
路径下 2868 个 Git 文件条目，路径、模式、对象摘要全部相同。两套系统清单的
2540 项 sources 也逐项一致。锁定的 lwIP 源压缩包 SHA-256 为
`83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。

在全新的外置目录按相同命令使用相同工具链重建，构建 ID 和 ISO 摘要与前次
相同。本次系统清单 SHA-256 为
`fd681e6bea5981e8f60ff44378304e06606bc95d6ee78746952437d67c61a54d`，
普通 SDK 清单为 `a8e6b64fae98e57766de99b81ce47d0d95ec02deb1f2ca1710d1f5c9c6ee3c7b`，
主线复跑报告为 `10f6272b0c3ce350b44d475413819c46c4c847e030b866dd116c903ae99a32a8`。
两次构建的清单和两份直接链接的探针 ELF 各自绑定。七阶段均通过，使用量与
上述样本峰值一致。Net2 和 Mobius 在不可用阶段没有有效容量样本。带独立客户时，
回收两个压力工作者后的空闲页、任务、完成项恢复至 (121117, 7, 5)。
关闭两个服务后恢复至 (129540, 2, 0)。复跑的 QEMU、工作盘配置和实占与
第一次相同。外置目录实际占用采样峰值 117844 KiB，使用一台 QEMU，无容器。

另对同次构建的系统与普通 SDK 运行
`python3 scripts/resource_capacity_audit.py --system build/f20_combined/manifest.json --native-sdk build/f20_combined/sdk/manifest.json`，
声明容量和身份绑定返回 `consistent`。线程 SDK 和 glibc SDK 未加入本次审计。
混合负载观察到的首个 Files 拒绝是单会话句柄限额。ECS、gnome-wechat 进程资源
实测、连续全局峰值及额外服务池耗尽属于后续验收。

两次 [原始 JSON 报告及可逆 gzip 串口](../reports/f20_combined_resources_20261202/manifest.json)
均由一个平铺索引核对。串口只增加无文件名和时间戳的 gzip 封装，解压后与原记录逐字节一致。
