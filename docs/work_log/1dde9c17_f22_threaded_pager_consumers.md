# F22 多线程页映射消费者

日期：2026-12-06。基线 `de7ce45bc2f0b91e39f6c290ddf4d7d87a6b6143`，
分支 `codex/f22-threaded-pager-consumers`。本组独立推进 F22，不依赖尚未合并的
F24 AP/SMP 修改，不修改 `file_page_cache.cpp` 或 `docs/state.md`。

## 问题与实现

已有原生 pager 支持多段只读、共享只读和私有 COW 映射，但消费者和提供者都被
单线程判断拒绝。只删除这一限制会留下三个真实问题：每进程一个 pending-call
预留不足以保证多个消费者线程缺页，同页第二个 token 会因第一份叶项已发布而
永远无法完成，以及直接置 ready 会绕过所属 CPU 的调度唤醒入口。

本组在 `src/kernel/arch/x86_64/tasks.cpp` 完成：

- 消费者允许先建立映射再启用线程，或在已有线程后建立映射。提供者继续单线程，
  两种角色不兼任，既有 fork 和提供者 exec 边界保持。
- 在线消费者逐线程预留 pending-call 槽，包含未 start 的 reservation。首次映射
  按实际线程数准入；后续 prepare 在分配前检查，成功后才增加预留。reap 和最后
  一个在线端点关闭各自准确归还预留，离线驻留页不占调用槽。
- 实际消费者线程最多 8 个，仍受全局 32 槽与普通调用占用约束。专用端点仅能绑定
  一个 PID/image/range，最多一份跨进程 call 句柄；单线程至多一个缺页，所以每个
  endpoint 的 queued call 不超过原有 8 槽，提供者的 8 个未消费 token 上限不变。
- 首次成功供页只安装、计费一次，完成相同 PID/image/binding/page 的全部有效等待。
  各等待保留原 deadline，同页迟到 token 返回 stale。显式 fail 仅完成对应请求，
  端点关闭取消该端点全部请求，异页独立。
- 缺页完成经过 `ready_with`，调度交付对 `file_fault` 保留完整异常帧。成功重试
  原指令；失败保留原地址和异常种类，沿用整进程异常终止。

没有新增 syscall、ABI 布局、feature 位或 Files wire。契约、ABI 登记和原生 SDK
说明同步，旧内核的消费者 denied/unsupported 结果明确保留。SDK mapping 对象
的建立、观测和解除仍由调用方串行化。已有 delegation host 抽取器增加两个新
helper 依赖；不扩大它的验证范围。

## 执行与结果

实际命令如下，输出目录由调用者指定在源码树外；变量表示本轮外置输出。

```sh
python3 tests/f22_threaded_pager_host.py --sanitize
python3 scripts/build.py --output-dir "$F22_SYSTEM"
python3 tests/f22_threaded_pager_guest.py --system "$F22_SYSTEM" --output "$F22_GUEST"
```

后两条在恢复的 x86-64 SDK 执行环境中运行。宿主编译器 GCC 14.2.0，目标 GCC
16.2.0、Binutils 2.47.20260726、NASM 3.02。默认普通内核，BSP，未启用 VM/COW
诊断 profile。构建和客体均独占执行；构建输出约 67 MiB，最终客体输出约 373 KiB。

宿主验证直接抽取生产 records、VMA 操作、map/queue/complete、调度唤醒和 thread
prepare 分支；物理存储、页表发布、用户地址可访问性是显式边界。ASan、UBSan
通过，因执行器 ptrace 限制关闭 LeakSanitizer，不宣称进行了泄漏扫描。通过的五组：

| 检查 | 观察 |
| --- | --- |
| 映射准入 | 现有线程计费、多段共享预留、超过 8 线程与全局池不足拒绝且句柄/VMA 不变 |
| prepare | 内核栈/用户页分配失败不增加预留，第 9 线程拒绝，回收和重复释放准确 |
| 同页完成 | 同页两个已交付 token 一次供页完成，异页保持挂起，全部异常帧字节不变 |
| 失败与取消 | 资源不足保持原 token，原 deadline 终态，显式 fail 与端点关闭范围准确 |
| 共享页 | queued 同页等待同时完成，不可变 grant 只增加一个叶项引用 |

最终原生客体使用真实 Files 内容 pin 和不可变 grant。主线程配置 16 线程 profile，
成功预留 7 个工作线程，加主线程达到 8；第 9 个被拒绝，abort 后用户页恢复。
随后 3 个真实工作线程同时读取同页/异页，共享和私有映射各一轮：6 次 CPU 冷缺页、
4 份成功叶项供给、2 个重复 token 返回 stale。冷读保留 RAX sentinel，私有 COW
写入对同进程线程可见，共享源字节保持。所有线程 join 后的逻辑驻留分别只增 2 页；
解除映射后页数恢复，进程退出并 wait 后全局快照完全一致。

```text
F22_THREADED_LIMIT 11 8
F22_THREADED_SHARED 11 3
F22_THREADED_PRIVATE 11 3
F22_THREADED_PROVIDER_DONE 10 6
F22_THREADED_CLIENT_DONE 11 0
PASS F22 threaded pager native consumer
```

前后 `resources=[129522,2,0]`；endpoint、notification、wait set、grant、mapping、
pending call 均为 0 占用；Files `used=[1,0,0,0]`、`pinned=0`、`closing=0`，
挂载和恢复状态保持。最终报告 `status=passed`。

过程里首次 preflight 因构建期间增加旧 host 抽取依赖而拒绝源码绑定；暂缓该两行
后首次实际 guest 的共享/私有阶段通过，收尾失败于测试提供者发送确认后立即退出、
旧单槽控制通道丢弃未读确认。fixture 改为消费者发送完成后等待提供者通道闭合。
刷新默认构建后，同一场景通过；生产内核没有因这次 fixture 修正而改变。最终构建
包含旧 host 适配和最终 guest fixture，运行前后完整源码/产物绑定通过。
guest 完成后，仅在 `file_page_cache.hpp` 注释补充普通 SDK 主线程先构造、控制操作
与 Files client 串行化、解除前停止工作线程访问的边界；该注释和本工作记录未重新
构建。受测生产内核和所有新 host/guest 代码字节保持上述身份，不宣称最终全部
文档/头文件文本与已构建 SDK 完全相同。暂存差异检查通过，公开路径扫描无发现。

## 最小产物身份

最终 build ID：`a2d67e4831a95fe8`。以下是受测原件摘要；不提交二进制或原始日志。

| 内容 | SHA-256 |
| --- | --- |
| 生产 `tasks.cpp` | `3524069ebebca091a96b694737a975cae0f168a6902f03495e1ac6dba63e80a3` |
| 新 host runner | `b60af7d77364ca05aa4a194e876218eea19f1e83c853700dd34e3bdbffd67a1f` |
| 新 host fixture | `82345a0b5ab99ff9e4166ec45dc68bd96317ad213b95db259f6921faaaa0ff31` |
| 新 guest runner | `3663eb0015ef20437e0d780b123e2df305980066db629f1f2ed9ab349e2266d2` |
| 新 guest fixture | `c97b247bbdb4454e427f5e7fc9389c2c75506f252f0fb66c9e38c9eeae4b959f` |
| 系统 manifest | `3bcc0c4d3d0d70c0be6c6def21babae16a4e01fb005ccfe65279ba3dfc0f5746` |
| kernel ELF | `273d8f3dfe7e653e8169a43a39b8fdd9ad7e8c40e41aa64f5b7dcfe90b7387fd` |
| install ISO | `07842046c4551c187fbcd55c992f7d9cd29dfcde940f47f37bc4c9dae24b0294` |
| SDK manifest | `4a44ab55288c5748c2a0f3bdef54cbf2ab1e9730c0b21a7fea80004dab742fdf` |
| guest ELF | `df3f90f9f89631ba96f7506503c98a89c0ed72083bb9f6f4014cc8eb422dd817` |
| guest report | `4ef024920f471f90813c184d08cb2254adf04671484228e5d97f3497bc0c9699` |

## 范围与后续组合

未运行广泛历史回归或 SMP 矩阵。此记录仅证明 BSP 原生线程机制，不授予普通
单线程 libc、线程提供者、fork 继承映射或 F26 应用卷文件映射资格。文件内容 pin
取得/释放协议沿用原实现；共享可写映射与持久写回仍按独立契约推进。

后续组合 F24 时保留 `deliver_scheduler_wake` 的 wait-generation 清理，并使本组
file-fault 分支位于清理之后、改写 syscall RAX 之前。组合 F20 压力诊断时保留资源
失败点的诊断 helper，同时适配本组 host 的诊断采样边界。不要把本轮 BSP 结果
自动登记为组合后 SMP 资格。

### F20 同批 host 组合适配

在 F22 `6a5aa96a` 之后追加，仅修改新 host fixture 的三个边界：`memory_status`
提供诊断采样，`budget_admit` 保留两参调用并接受可选失败域指针，`pager_pressure`
返回原 resources。分类与格式由 F20 的独立 production seam 验证，本组不重复。

使用 `git merge-file --stdout` 将 F20 `6b2bcf7d5a1919ce6db775f24b88254246b473cd`
的 tasks.cpp 与 F22 tasks.cpp 按共同基线合成到临时源码副本，未修改工作树生产文件。
现有 `f22_threaded_pager_host.main()` 仅将 ROOT 指向该副本，运行一次 `--sanitize`，
上述五组均通过。合成 tasks SHA-256 为
`78fdb92d451a351e9dd5b4553c1a21850058f36131a46c03e280fb33a9a10d3f`。
适配后 host fixture SHA-256 为
`e9b8dc92ed8d445f7bd3a2d8d5ee2dbbacdce333b3a1a911e9a50d01f9d4facf`。

默认 runner 仍提取当前 F22 独立树，原两参预算调用保持兼容。未增加 guest、重构建
或矩阵，未把这一 host 结果替换为新的客体资格；前文的原始 host/guest 摘要保留。
