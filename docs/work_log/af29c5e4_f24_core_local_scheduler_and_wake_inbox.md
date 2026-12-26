# F24 core local scheduler and wake inbox

2026-12-06 · 基线 `762a21e` · 分支 `codex/f24-scheduler-foundation`。

## 范围与结果

本模块把实际单 CPU 调度器的 current thread/process、扫描 cursor、CPU accounting、
idle 与调度序列归到 `core_state`，保留原对象表扫描和调度策略。线程 owner 默认 BSP；
普通选择与 IPC 直接交接检查 owner，不能把另一 CPU 所属线程选到本 CPU。

新增生产使用的有界 wake inbox。所有阻塞入口先推进等待代次；`ready_with` 发布
slot、非复用 TID、owner、wait generation 和结果，由 owner 验证后修改保存现场、
清理 pin 并转 ready。重复记录只交付第一个终态，旧等待、线程槽复用及关闭后的
记录被丢弃。当前 BSP 同步 drain，保持既有直接 IPC 与立即 ready 扫描语义。

队列用 acquire/release try-lock，成功才发布递增序列，满、争用、错误 CPU、无效
身份及序列耗尽均返回明确错误且不改变队列。pop 后释放锁，再做 pin/thread 清理；
每轮 drain 至多 32 项。BSP 无远端 producer、入口已串行，队列满或争用属于不变量
破坏，打印诊断并停止，不能悄悄丢掉最后一个唤醒。AP adapter 必须处理队列错误和
发送 IPI，不能直接复用这个本地立即完成入口。

新代码为内核内部机制，公共 syscall、SDK、线程 wire layout、权限与期限不变。
没有新增 newlib 依赖。`docs/state.md` 留给合并者，按 Discipline 末节只更新本记录
与专项契约；工作区草稿 `STATE_L.md` 不入提交。

## 定向验证

工具：Debian g++ 14.2.0；宿主 C++20。以下命令从仓库根执行，外置输出用变量
`f24_out` 表达；本次产物约 12 MiB，源码工作树约 53 MiB。

```sh
f24_out=../build_f24
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread \
  -I src/kernel -I src/kernel/include -I src/shared/include \
  tests/scheduler_core_host_test.cpp -o "$f24_out/scheduler_core_host"
"$f24_out/scheduler_core_host"
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  -I src/kernel -I src/kernel/include -I src/shared/include \
  tests/scheduler_core_host_test.cpp -o "$f24_out/scheduler_core_sanitized"
ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$f24_out/scheduler_core_sanitized"
python3 tests/kernel_process_wait_race_test.py --output "$f24_out/wait_host"
python3 tests/kernel_process_wait_race_test.py --sanitize --output "$f24_out/wait_sanitized"
python3 tests/kernel_runtime_compile.py --output-dir "$f24_out/kernel_compile"
```

- **PASS** 生产 core/inbox 的 owner 拒绝、非复用等待代次、FIFO、满队列、错误消费者
  与未修改失败；2 个宿主 producer 经 7 槽队列交付 2000 项，逐 producer 有序、数据
  完整且 exactly-once，最终队列为空、发布序列为 2000。普通和 ASan/UBSan 均通过。
- **PASS** 抽取真实 `arm_thread_wait`、`ready_with`、drain/delivery 的旧代次、重复、
  close/slot reuse 检查，以及已有 IPC 期限、Files reply、process wait/exit 回归。
  普通回归通过；最终新增 queue-delivery 断言随 ASan/UBSan 回归通过，共 19 组输出。
- **PASS** 现有严格内核对象检查：default/eager/vm1/cow1、paging/cpu_time/exceptions。
  使用 declaration-only generated-image 头，未链接；最后补充 owner/TID 校验后重编
  default 对象通过。宿主对象编译不代表 XOS boot 或目标工具链资格。
- **环境限制** 第一次独立 inbox sanitizer 运行在退出时被 LeakSanitizer 的 ptrace
  限制中止；保持 ASan/UBSan，设置 `detect_leaks=0` 后同一二进制通过。LSan 未运行，
  没有把该次环境失败改记成功。既有 wait runner 本来就明确关闭 LSan。
- **NOT_RUN** AP/IPI、迁移、TLB shootdown、SMP 共享表锁和跨核退出/撤销，1/2/4-vCPU
  guest 与交互尾延迟。当前环境没有 NASM/QEMU，不作整体 F24 完成或 Gate A 全通过声明。

临时日志/编译命令在外置 `kernel_compile/compile.json`、
`wait_host/report.json`、`wait_sanitized/report.json`；持久结论及关键输入如下。

| 源文件 | SHA-256 |
|---|---|
| `src/kernel/core/scheduler_core.hpp` | `854217c24e0c02623cef47d1acc9b8dc878b737ea4689ec2ad430442b6e30d83` |
| `src/kernel/core/thread_lifecycle.hpp` | `4335525ea5b3b519b9d211a4cad7a70b604ccf20eaf6357fce957aad6520cfb1` |
| `src/kernel/arch/x86_64/tasks.cpp` | `8fea576c2903b66fee7d160fc7fe681899f5c17a1b6d6b066d8f04840f563d9e` |
| `tests/scheduler_core_host_test.cpp` | `c03325b28f4f1e26f67cd1f8084fddaf875083eaca6ddcb412dc5e8010f5c300` |
| `tests/kernel_process_wait_race_test.cpp` | `ec24f82f20e51c94c0842158403df5d78a3a0253c77176c2ea492111421e53cd` |
| `tests/kernel_process_wait_race_test.py` | `a67cb6a8c932045f131476ac9967870bbc7ae9d991a7b6af50b603e186bf6034` |

## 下一模块与边界

增加可信 AP/current-CPU adapter、IPI 送达和迁移事务之前，必须先把线程/对象表查找、
发布阻塞谓词、close/reap 和 pin 生命周期纳入明确锁顺序。inbox 只同步队列字节，
不能替代这些引用/权限规则，也不让现有全局表天然 SMP-safe。地址空间代次及
TLB rendezvous 独立推进，超时继续遵守 quarantine，不能提前回收 backing。

F24 继续开放；这一 PR 交付已接入 BSP 的生产基础模块及其定向宿主证据。
