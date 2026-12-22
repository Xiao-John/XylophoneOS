# fcc0659a · F20–F27 ordered mainline integration and remaining boundaries

日期：2026-12-06。基线为上一轮已合入的 `de7ce45b`。用户明确要求把 F24–F27 也纳入现有 PR 队列，按依赖顺序全部合并，保留独立模块提交并采用最小定向检查。

## 顺序与交付

使用普通 merge commit；有堆叠基线的 PR 在前置项进入 main 后再改基线。冲突在原模块分支合入当前 main 后解决，远端更新与合并均核对预期 head；没有强推或直接改 main。经远端重新发布的冲突修正逐一核对本地与 GitHub tree，保留原始 PR 历史。

| PR | 模块 | 主线合并提交 |
| --- | --- | --- |
| [#569](https://github.com/Xiao-John/XylophoneOS/pull/569) | feat(f24): gate address-space reclamation on TLB retirement | `fa53c31b5a37c33f9488afe621ae13d41c2d4475` |
| [#571](https://github.com/Xiao-John/XylophoneOS/pull/571) | feat(f25): add native IPC timer and cancellation mixed wait | `e642da9a17e7491a16c0419d7717c91380c521cf` |
| [#572](https://github.com/Xiao-John/XylophoneOS/pull/572) | feat(f27): expose storage observations and align raw 4KiB reads | `07992c23f2f9e0bf9885dcd3e82e18d6bb5ce94a` |
| [#580](https://github.com/Xiao-John/XylophoneOS/pull/580) | feat(f26): retain open objects and reclaim snapshot space | `e352dda529806c05569d2c0dc0500ae89dc7759a` |
| [#581](https://github.com/Xiao-John/XylophoneOS/pull/581) | feat(f25): preserve notification events across mixed-wait cancellation | `6b1c5797137395f0f6eba41cfc4098a7ff08ae26` |
| [#582](https://github.com/Xiao-John/XylophoneOS/pull/582) | feat(f27): recover failed storage through queue and Files teardown | `5bac716859174b52839059eb27c1d8d1d441e3da` |
| [#585](https://github.com/Xiao-John/XylophoneOS/pull/585) | feat(f24): pass validated CPU and DMA topology from BIOS boot | `7a976f34ecb8bcb1fef34d99ebacf8d789cb29c5` |
| [#587](https://github.com/Xiao-John/XylophoneOS/pull/587) | feat(f27): add userspace NVMe queues and namespace block I/O | `3703e44b154eb1c7d28c851d9092d0f3da0f0793` |
| [#589](https://github.com/Xiao-John/XylophoneOS/pull/589) | feat(f25): mix device IRQs and leased glibc descriptors | `cc6ee3d36d5ad62c52d37f8ff871cf154cb60c45` |
| [#591](https://github.com/Xiao-John/XylophoneOS/pull/591) | feat(f25): unify terminal UART wait and shutdown lifecycle | `78a204afef8e3bbda663ba2ef0323a5d0c675dcd` |
| [#592](https://github.com/Xiao-John/XylophoneOS/pull/592) | feat(f24): run user processes across xAPIC cores with TLB reclamation | `366c42da92ea81da947b0eca3174b05c10a72859` |
| [#594](https://github.com/Xiao-John/XylophoneOS/pull/594) | fix(f24): preserve grant ownership when remote TLB revocation fails | `07093d2c1a7eded4001c80ca633ba65ceb09bcca` |
| [#595](https://github.com/Xiao-John/XylophoneOS/pull/595) | feat(f25): add nonblocking terminal FD readiness with retained query ownership | `61358bfce625da8afe5491944a05429331cb1845` |
| [#596](https://github.com/Xiao-John/XylophoneOS/pull/596) | feat(f27): isolate native NVMe DMA with fail-closed Intel VT-d domains | `b9ecfdaedaf70d09c609dd4b4fccb31327858ee0` |
| [#597](https://github.com/Xiao-John/XylophoneOS/pull/597) | feat(f26): expose persistent application volumes through authenticated Files sessions | `15781a6f9f112089fc1132afaa21917904da0867` |
| [#598](https://github.com/Xiao-John/XylophoneOS/pull/598) | fix(f24): reserve local VM publication before irreversible copyout effects | `b1f066d1144f946975d4b2c1c0085d8436e82fc8` |
| [#599](https://github.com/Xiao-John/XylophoneOS/pull/599) | feat(f26): replace inline file data with reclaimable on-disk COW page trees | `0cf2e5ec5f42f97bf06cab2c22e381f71dd8dbba` |
| [#600](https://github.com/Xiao-John/XylophoneOS/pull/600) | test(f24): adapt existing production fixtures to CPU-local accessors | `bbf43e1960aa69106812b5baf1bbf8d9fb625763` |
| [#602](https://github.com/Xiao-John/XylophoneOS/pull/602) | fix(f24/f27): retain process identity and DMA charges through quarantine | `e22e3ef197c9e9af498cebe30c2a9106d09dc11e` |
| [#603](https://github.com/Xiao-John/XylophoneOS/pull/603) | feat(f26/f27): recover application volumes on native 4Kn storage | `c419e82a75d06c3473fff967003053619c384447` |
| [#604](https://github.com/Xiao-John/XylophoneOS/pull/604) | docs(f24-f27): record integrated four-CPU NVMe and VT-d run | `2c9936c00a9d82ec98f7069211910facd36879fa` |
| [#605](https://github.com/Xiao-John/XylophoneOS/pull/605) | test(f26/f27): qualify bounded 3MiB native cold mount | `225d00311332defb6ab3bccb86bd29accf4d1bed` |
| [#606](https://github.com/Xiao-John/XylophoneOS/pull/606) | F21: reclaim file cache pages within the original fault deadline | `a958068e2de71dd65a38a62811b5cae7ebbf50b5` |
| [#607](https://github.com/Xiao-John/XylophoneOS/pull/607) | F22: support bounded threaded pager consumers | `156bc81b5953297708dde22cbd899c23bc518d3c` |
| [#608](https://github.com/Xiao-John/XylophoneOS/pull/608) | F23: configure Files descriptions independently of process FDs | `8b83b8dedbd35a3ba1c1ba8dd7db3048f3f74e05` |
| [#609](https://github.com/Xiao-John/XylophoneOS/pull/609) | F20: classify file pager resource rejections | [以本PR合并记录为准](https://github.com/Xiao-John/XylophoneOS/pull/609) |

## 本次确实需要的兼容修正

- F25 与 F28/F29 的 SDK 追加段落保留各自接口；Net2 并发连接、leased descriptor wait 与队列回收保持。
- PCI 观察者同时保留 Sound、NVMe 与空页表回收；NVMe 光盘启动与 PCM 共用时，IDE 使用 08.0，Sound 保持 07.0。
- SMP 合并保留 F11 的每 CPU SYSCALL 栈、LSTAR/TSS、代次唤醒与退出屏障；关闭中的执行域在 vector129 路径先进入调度。完整记录见 [F24/F11 主线修正](d16d49c2_f24_f11_mainline_reconcile.md)。
- Files op44 在存储 reset 前撤销 FAT 与应用卷旧句柄和授权，拒绝健康应用消费者的恢复请求；完整恢复尾部要求所有配置消费者都恢复成功。失败保持离线，成功使用新代次。
- 进程仍有设备映射或 DMA quarantine 时保留 PID、CR3、线程和预算；等待真实 TLB/设备所有权屏障后才回收。
- F22 新消费者路径使用 CPU 本地 accessor，异常供页唤醒在清理代次后保留完整寄存器帧；线程供页额度在实际回收后归还。
- F23 新容量只调整 Files v2 全局 description 池；F26 原生应用服务每会话 64 handles、全局 128 descriptions 保持独立。
- F20 供页拒绝记录从当前 CPU 读取提供者身份，仍返回原错误并保留原 token、期限和回滚。

## 最小定向验证

历史模块检查和客体报告继续绑定各自原始输入；以下是这次主线冲突所需的检查，不重跑完整矩阵。

| 组合 | 本轮结果 |
| --- | --- |
| F25/F28 Net2 | 实际 glibc Net2 socket host 单次通过。 |
| PCI / F29 Sound / F27 NVMe | 观察者与空页表回收 host 通过；加入 VT-d 时单次观察者 host 14 项通过。 |
| F24 / F11 | 默认系统构建通过；一次有限 4 CPU 客体通过 7 个集成场景及未绑定 SYSCALL 拒绝。实际观察 SYSCALL CPU 0/3、owner wake 2→3 和 2→0；不声称四核入口同时全部覆盖。 |
| F26 Files / 存储恢复 | 实际服务 host 在 #597 的准入恢复入口通过 509 checks；#603 完整恢复与页树组合单次通过 702 checks，无 fixture 改写。 |
| F24/F27 设备身份保留 | task capacity host 14 项通过，含 TLB 延后回收及设备占用阻止 exec/reap；只适配真实执行域边界。 |
| QEMU 参数组合 | 4 CPU、4096-byte NVMe、VT-d、PCM 与独立光盘槽位组成正确；参数检查本身不增加客体资格。 |
| F21 有界缓存回收 | 原模块实际生产 host、sanitizer、旧实现负控和锁定对象编译证据保留；最终 main 自动合并，无新增压力 guest。 |
| F22 线程供页 | SMP 生产 host 五组（ASan/UBSan）通过；默认完整构建和一次 4 CPU、三 worker 客体通过。六次缺页、四次实际供页、两个迟到 token 拒绝，退出后各资源精确回到基线；逐次 fault/supply 的 CPU 未采样。 |
| F23 description 容量 | 单次 FD256 / Files288 / descriptions1280 的实际 Files/FatFs host 通过，另两项 description 审计通过；服务与 fixture 无需适配，不重跑旧矩阵。 |
| F20 供页拒绝诊断 | SMP/F22/F23最终组合的实际诊断host单次通过，锁定GCC16.2.0/x86_64-elf完整tasks.cpp单对象编译通过；未重跑sanitizer、guest或整机构建。 |

F22 本次受测提交 `d0bd974337770f73c18ac117cefea3c5117bc441`，tree `37e12a87caded45df349696c3c8481f7742d2a5e`，build `215b78c5c3af7a7c`。报告确认 requested/online CPUs 均为 4；物理页、任务、completion 从 `[129461,2,0]` 回到同一基线，IPC 占用和 Files pin/description 亦回收。[模块记录](1dde9c17_f22_threaded_pager_consumers.md) 保留产物摘要。

F24/F11 本次受测生产提交 `9993976a49c6c2fa52e433958023abed08a5fc62`，build `2e8d40e3dfce211a`，ISO SHA-256 `5e46b7cb5204aa516c6440e91752a838535b64dae051451c409845327e45f66d`。收尾仅补文档，未把不同树冒充同一受测输入。

#604 记录的旧 F24–F27 集成树与本次 F11/F28/F29 主线保持独立。#605 的 3 MiB 冷挂载已在单核、600 秒观察窗内通过，Files→Xshell 约 90.9 秒；它修正观察窗，不是性能修复，也不是多核 3 MiB 资格。

F20本次受测提交为 `8bdbbbfc8b3a34433cd844b8e27199ca16e87524`，tree为
`1839336bd5e0c1754c7469099b651fb0adce3ebf`。锁定单对象为5,330,032字节，
SHA-256 `48b0d7fb1f4c530e0c0111f4b4272173093c8d995ebc5f0bc26d051b5d66ab73`。
接入#608最终main后，src、scripts、tests、config四个子树与该受测提交完全一致，
仅记录与父关系变化；本PR最后一次更新state及路线不改变这些输入。
[诊断记录](9a4269e7_f20_pager_pressure_observation.md)保留具体输入摘要。

## 剩余边界

- F20/F31：真实 ECS 档的联合峰值、交互尾延迟、XOS 内重建及新产物启动仍独立推进。
- F21：已交付稀疏物理元数据、零页匿名回收和有界页缓存回收；未新增全局压力水位、通用应急池或任意消费者的回收策略。
- F22：provider 仍单线程；fork 继承映射、F26 应用卷 mmap、共享可写映射和持久写回尚未获得本次资格。
- F23：新 1280 description 配置为实际服务 host 结果，未重建整套 GNU/SDK 容量矩阵或新增该 profile 客体。
- F24：最多 4 CPU，不同进程可并行；一个进程的线程仍由一个 CPU 执行，共享内核变更经全局入口门。完整混跑、尾延迟、入口持有 CPU 失效隔离及同地址空间多 CPU 并行仍未完成。
- F25：统一等待及设备/FD 适配已实现；本次 GNU FD host 不扩写为新四核 GNU FD 客体或完整 libc select/poll 资格。
- F26/F27：应用卷仍有 32 文件对象、平坦名字空间与最多 256 MiB 共享物理池；64 位稀疏偏移不等于无限容量。VT-d 范围仍为已实现的单 DRHD、segment 0 和受支持根总线 endpoint；4Kn FAT、通用 PCI 桥、掉电矩阵及物理硬件另验。
- F28/F29：网络配置和服务端消费者、PCM 进程树公平性、重采样/采集及持续播放质量按需求继续；现有网络、图形与音频证据不扩大成整机资格。

全局状态与底座路线仅在本次最终整合更新一次；各模块原工作记录和失败记录保持可追溯。
