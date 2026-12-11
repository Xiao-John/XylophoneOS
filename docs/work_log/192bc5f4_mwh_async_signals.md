# MWH F13-C3 异步信号

开发基线为 #643 的 6834fef7。范围为活受控线程的运行现场捕获及已登记的字等待中断。
交付以实际 glibc 程序的无 syscall 计算线程、已登记 futex 等待和单独回收验收为准。

- 主 agent 负责共享 ABI/SDK、通用请求记录、原生字等待竞争夹具、契约、CI、
  汇总和串行构建验收。
- 内核 agent 负责 x86_64 的 execution_domain.inc 与 tasks.cpp。
- broker agent 负责 src/user/mwh/ 下现有消费者与 tests/mwh_linux_threads_host.py。
- 夹具 agent 负责 tests/fixtures/mwh/signal_probe.c 与 tests/mwh_dynamic_guest.py。
