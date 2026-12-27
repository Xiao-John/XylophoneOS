# 95a3c54b MWH Linux 单线程 fork 和 wait4 接入

2026-12-27，F13-D2。XOS 的 x86-64 受控程序已能从真实 Linux 系统调用处
创建、调度和等待直接子进程。Ubuntu glibc 2.35 的 fork 使用进程形式的
clone。相同的 glibc 与解释器无需修改。具体准入和错误码见
[Linux 进程契约](../contracts/mwh_linux_processes.md)。

## 实现

[launcher](../../src/user/mwh/launcher.cpp)在原有两条私有管道上按需预留空白目标。
[broker](../../src/user/mwh/broker.cpp)按绑定轮转执行系统调用、就绪通知和期限检查。
它通过 [F13-D1](../contracts/mwh_controlled_processes.md) 进行分批快照和精确回收。
每次 fork 的用户态映射账本按需提交。子进程开始调度前，broker 在冻结父线程时用
原子字交换完成 CHILD_SETTID 的快照，复制后立即恢复父字。拒绝非私有映射及不满足
单活主线程条件的创建。

[线程消费者](../../src/user/mwh/linux_threads.cpp)保留根进程 128 个上下文记录，
三个子进程各占一份单上下文记录。每个进程有独立的信号动作、掩码、队列和映射。
[描述符表](../../src/user/mwh/linux_descriptors.hpp)独立复制槽位，
所有槽位仍引用同一个打开文件描述池。新增信号发送者身份、子进程等待状态、
资源回滚和最后引用唤醒。子绑定支持期限和受控字等待，沿用单上下文退出路径。
[Linux 进程调用解码](../../src/user/mwh/linux_processes.hpp)处理 PID、标志与故障状态。

父进程的阻塞 wait4 用无限期限停驻，释放 30 秒陷入看门狗。子绑定退休时
op25 捕获父现场，op22/op23 恢复至原 SYSCALL，凭新的系统调用 token 领取
原生结果。状态写回 EFAULT 后仍可再等。信号终止与同值退出码分别记录。
初始 PID 先退出时，broker 撤销尚存子绑定。运行器确认原生资源归还。

## 构建与重放

快照基线为 `a751ff3e`，叠加上述消费者、子绑定等待支持及其探针。逐个核对
首轮 manifest 的 3182 项源码，其中 18 项与该基线不同。宿主为
macOS arm64，Python 3.12.15、Apple Clang 21.0.0、x86_64-elf GCC 16.2.0、
GNU ld 2.47.20260726、QEMU 11.1.2 TCG，虚拟机 512 MiB，独立临时 FAT32 工作盘。
系统与应用源码散列由实际构建回执指定。旧动态运行器的 Git 字段取自快照外层
工作区，不能用于替代源码散列。输入按 dynamic_inputs.json、thread_inputs.json 和
X11 输入锁准备，分别用 RUNTIME、HEADERS、X11 指定，OUT 取独立输出目录。

```sh
python3 -B scripts/build.py --quiet-demos-on-launch
for test in tests/mwh*host*.py; do
  python3 -B "$test" --sanitize
done
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Isrc/shared/include tests/mwh_linux_elf_test.cpp src/user/mwh/linux_elf.cpp \
  src/user/mwh/root_path.cpp -o "$OUT/elf_host"
"$OUT/elf_host"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Isrc/shared/include -Isrc/user/include tests/mwh_process_profile_host.cpp -o "$OUT/profile_host"
"$OUT/profile_host"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp -o "$OUT/table_host"
"$OUT/table_host"
for test in tests/mwh_inputs_test.py tests/mwh_linux_roles_test.py tests/mwh_linux_trace_test.py; do
  python3 -B "$test"
done
export XOS_QMP_TRANSPORT=pipe
for cpu in 1 4; do
  python3 -B tests/mwh_linux_process_guest.py --system build \
    --inputs "$RUNTIME" --thread-inputs "$HEADERS" --cpus "$cpu" --output "$OUT/g$cpu"
  python3 -B tests/mwh_x11_guest.py --system build --inputs "$RUNTIME" \
    --thread-inputs "$HEADERS" --x11-inputs "$X11" --cpus "$cpu" --output "$OUT/x$cpu"
  python3 -B tests/mwh_dynamic_guest.py --system build --inputs "$RUNTIME" \
    --thread-inputs "$HEADERS" --signals --async-signals --thread-capacity \
    --cpus "$cpu" --output "$OUT/d$cpu"
  python3 -B tests/mwh_descriptor_output_test.py "$OUT/d$cpu/serial.txt"
done
```

13 个独立 Python 宿主测试入口通过 ASan 和 UBSan。进程专项三组分别检查
参数解码、退出与故障状态、文件引用及管道最后关闭。线程消费者 59 项包含退出工作
线程与子进程共用 ID 序列、继承掩码和备用栈、私有 pending 清空、子进程退出清零。
现有 socketpair 名称测试也在本次快照执行。单独编译并运行 ELF 和根路径单元测试，
得到 `MWH_ELF_PATH_PASS`。另外，进程回执测试拒绝旧内核和 1632 个单比特
变体，执行域表测试得到 `binding=104 table=1680`。输入清单、角色和跟踪解析
三个 Python 单元测试入口各两例通过。

## 进程客体

[Linux C 探针](../../tests/fixtures/mwh/process_probe.c)及
[生命周期用例](../../tests/fixtures/mwh/process_lifetime.h)通过
[独立运行器](../../tests/mwh_linux_process_guest.py)在 x86-64 上执行。
每档运行 11 个模式，首尾各以一次 Ubuntu true 核对普通启动。每个模式完成后
分别检查空闲页、任务和完成槽。每档创建 15 个子进程，14 个由 Linux wait4
领取，另一个随初始 PID 退出回收。空闲页、任务和完成槽的首轮基线分别为
129441 / 2 / 0 和 129440 / 2 / 0。

| 模式 | 验收内容 |
| --- | --- |
| raw、glibc | PID、TID、PPID、TLS、栈和私有变量独立。父先读 ELF 首字节，子通过 dup 别名读取 EL，父从位置 3 读到 F。FD_CLOEXEC 独立，O_NONBLOCK 共享 |
| pipe | 双管道往返、空闲时 WNOHANG 保持原状态字、eventfd 传值 29、最后一个写者退出产生 EOF，父子均实际停驻并唤醒 |
| status | wait4(−1) 区分正常 exit(139) 与 SIGSEGV，核对停驻、捕获与系统调用重新进入 |
| reap | 无关 PID 返回 ECHILD，错误输出地址返回 EFAULT，重试取得退出码 37，再次等待返回 ECHILD |
| capacity | 依次分配 2、3、4，第四次创建得到 EAGAIN。回收 3 后新 PID 为 5。实际领取顺序为 3、5、4、2 |
| scope | 拒绝进程组、额外等待标志、rusage、非默认或阻塞 SIGCHLD、socket、epoll、错误 child_tid 和嵌套 fork，失败后重新创建成功 |
| memory | 子进程自行恢复 NONE 页、写入私有页并撤销映射，再映射和解除 160 页。父维持原内容且能独立改保护 |
| fault | 子读无访问权限页产生真实向量 14，父领取 SIGSEGV，父进程继续运行 |
| orphan | 子停驻于 pause，父用 WNOHANG 确认子仍存活，然后先行退出。资源回到启动前计数 |
| long | 子进程睡眠 32 秒，父 wait4 跨越 30 秒陷入看门狗，取得退出码 37。单调时钟测量至少 32 秒 |

## 同一运行时的交叉回归

首轮进程两档均 13/13 通过。XCB 两档各 4/4 通过，核对缺少桌面授权、
禁用显示、路径和抽象两种连接。在两种连接中均收到原生键盘事件，逐像素核对
红卡、绿卡和关闭后三帧。每档重复后桌面会话、窗口、输入、drawable 和 grant
全部清零。桌面运行时的页、任务和完成槽基线分别为 123193 / 4 / 2 和
123192 / 4 / 2。进程、动态和 XCB 回执中的首轮 MWH ELF 摘要一致。

动态运行器两档各 33/33 通过，包含重复 pthread、同步与异步信号、SA_RESTART、
备用栈、文件描述符、epoll、Unix 消息与 SCM_RIGHTS、memfd 压力、管道和混合 IPC。
容量用例的应用树达到 3 个进程和 128/128 个线程。125 个工作线程分两组停驻并
全部被唤醒，额外创建请求得到 EAGAIN，join 后新 TID 为 127。长睡眠分别实测
60.00 和 60.01 秒。每例结束后空闲页、任务和完成槽分别回到 129366 / 3 / 1 与
129365 / 3 / 1。两份串口均通过 11 个描述符探针与 memfd 压力用例的独立重放，
损坏样本均被拒绝。三套运行器共 100 项检查。

[独立 Linux 对照](3cd23d43_mwh_process_linux_control.md)在 Linux 5.15.0-25
单核和四核各执行同一进程 ELF 的 raw、glibc、pipe、status、memory、fault、
long 七个模式。其余四个模式检查 MWH 特有的限制或回收规则。

| 首轮输入或输出 | SHA-256 |
| --- | --- |
| 系统源码 | `4a12f3599210fa7b989dd627ab687a46238582321257fd4bfbe3c21abf6c5e9d` |
| 系统 manifest | `4f67b6a7c2d59844dd1275529726ed4c9f40f45814d862478ff39845e6ac3017` |
| ISO | `aeadad35a6a299407266403c104eb69e448bbb498c2132e9c408c36a5e930b72` |
| SDK manifest | `a8868704a7e1e7a331b2770b6f8172d78d9c1cc6a51d599851d2b398989c70e0` |
| MWH ELF | `9c10e60340d6e21b1f8a16618e963a109315880b7d678dcad4de0efc6b2d7547` |
| Linux 进程探针 ELF | `6eea5669255d24109fe0eeaaf226376552e17750b84e9a5010fe5305e6761b4e` |
| 进程 1 vCPU 报告 | `57f942d825645aad05d8170c6056db054ba073f42fca94516518224ced2f7783` |
| 进程 4 vCPU 报告 | `2205cbfd24fe7797eb99f58c4f6b126692db9cdfead985764d6afa1680a0ddf6` |
| 进程 1 vCPU 串口 | `d65e0922a925c13e973da8494d9467b7b587152aaee9c804cc64bfc5e02d4de2` |
| 进程 4 vCPU 串口 | `9b4ac972be8b82100c21547b73ba24187d949ee03d9a7afd90ec1c3ad9836d69` |
| 动态 1 vCPU 报告 | `5edf5975dc89104ce77b7bb2f338a58c92ad5109a5fd3ffcb7eed6f3408242f9` |
| 动态 4 vCPU 报告 | `76d3e356ec18e7001f5541eb21c9c8118fbc8cd058b9925e93a9842b10a35352` |
| 动态 1 vCPU 串口 | `a17c56475a5f672e50948a2dfa0e86f58ecd42d021d23abc4b66fe6cbffab74e` |
| 动态 4 vCPU 串口 | `dcbfab3b51cf98a500d05707a1f8ce301ee502cc2b5837fc393b9818bd08186b` |
| XCB 1 vCPU 报告 | `16768405297b9f87ea7920499ece9ec61aa90ae8d54f86606827a0cf45572ab2` |
| XCB 4 vCPU 报告 | `118d327313d98a5f9f250a5a1de32ed7fc34594e33652aa02d63c581717bb7b7` |
| XCB 1 vCPU 串口 | `001957951e0fc261dd0356d06beedc0021595429ca4d431703c9b100614d24c3` |
| XCB 4 vCPU 串口 | `6669a9816b19119127ae1e2c441cfd5d4ca1fa4694fd584603760f2c097b6375` |

## 修正与边界

初次编译因两个 deadline 同名触发 Werror=shadow，已区分握手与事件期限。
首版运行器按正数提取所有标记，报告的停驻数组遗漏了串口中的 wait4(−1)。
两档原始串口各有两次 −1 停驻。修正后只允许等待选择器为负，逐次要求
deadline_wait 捕获后出现新的 wait4 陷入。损坏串口重放还发现，若忽略捕获后的
结果行，EFAULT 后重试可能被误认为首次重新进入。检查已要求在下一条结果之前
重新进入。首轮串口重放 26 项均通过。对每个含停驻的模式，分别把首个等待选择器
改为 −9 和 99999、删除捕获、删除重入或把领取 PID 改为 −1。单核 35 份、
四核 45 份损坏记录均被拒绝。

## 第二轮进程验收

重新构建后对比两份 manifest，3182 项中仅
`tests/mwh_linux_process_guest.py` 不同。原生构建回执的 28 项输入全部与
交付树一致。两个 CPU 档位均生成与首轮相同的 MWH ELF 和 Linux 进程探针 ELF。
重放时先运行上文构建命令，再对两档各执行进程运行器，分别选尚未创建的目录输出。

单核和四核均通过 13/13。每档创建 15 个子进程并领取 14 个结果，另一个子进程
在父退出时回收。每项实际资源计数均恢复为首轮进程基线。单核 7 次、四核 9 次
阻塞 wait4 都捕获并再次进入，其中 −1 选择器分别出现 1 次和 2 次。两端管道
停驻和唤醒按 TID 一一匹配，单核 4 次，四核 3 次。诊断中唯一不支持的调用
为既有的 rseq (334)。两份报告的 31 个绑定源码摘要均与交付工作树一致。
再次回放时 26 个正常用例和 75 个损坏变体均按预期判定。

| 第二轮输入或输出 | SHA-256 |
| --- | --- |
| 进程运行器 | `c3984c34c2a05f51bdcbddcfc359d600d91ebe9bd450b4c0e0c59fb63fda5361` |
| 系统源码 | `e57317f03646c0923fdb2ff33d676a21e11da30c933860b7f23e16f71e9af6b3` |
| 系统 manifest | `131b613932de6d094ebf3e4990d7f52c2c9d5fd8f479bec56c8d645ed286a14d` |
| ISO | `679600272e302570c9278e4313b42e5d7d0f3639926cacffc4409e5a30107bf2` |
| SDK manifest | `b7a568be48f5c61f427d3c4f6c10fbd6ff7f102840a1b9348eedb65d813e538f` |
| 进程 1 vCPU 报告 | `6a19bdad147ce32807ee165bf3b85f5343af2b8c02e757e9a18012d5abd49f0b` |
| 进程 4 vCPU 报告 | `9f680f03f559c1398f84585f70d18dcfd51283deb3bd923b2e70b550eeca0237` |
| 进程 1 vCPU 串口 | `455d4c4c58678718b268f6d81df3324840ac6a9c4f0eec712143cd6fea5d6000` |
| 进程 4 vCPU 串口 | `7ec28165c0bd6a08627b14f20d4b95a92a36f6cfd8d541efd8fc62b0f0640554` |

## 剩余范围

当前每实例支持一层、最多三个直接子进程。映射采用私有页复制。多线程 fork、
execve、进程间信号及完整 SIGCHLD、socket 与共享映射继承、跨进程 futex 和
实际应用进程树仍待后续验收。下一步可先在独立子进程中验证 Linux execve 的
原子镜像替换、失败回退与 FD_CLOEXEC，再推进需要 Unix IPC 继承的辅助进程。
