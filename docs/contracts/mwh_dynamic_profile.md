# MWH 动态 Linux 首片 profile

状态：implemented / passed_subset；F12 的用户态消费者。内核扩展及权限见
[mwh_runtime_memory](mwh_runtime_memory.md)，本 profile 不新增公共内核 ABI。

## 输入与分层

`src/user/mwh` 用导出的原生 XOS SDK 独立构建，安装为 `/bin/mwh`，由显式的
`exec-driver /bin/mwh /bin/program [args]` 取得构造子任务的授权。
私有文件根为 `/mwh/rootfs`；Linux 绝对路径经逐分量规范化，拒绝父目录分量。
只读 rootfs 不接入宿主路径。所有 Files 操作使用受认证的 broker 会话。

Linux x86-64 ET_DYN 主程序基址 0x40000000，PT_INTERP 基址 0x50000000。
用户态 reader 校验 PHDR/LOAD 几何、溢出、权限、入口、解释器与页重叠；不改输入 ELF。
launcher 提供 argc/argv、LC_ALL=C、auxv、实际随机字节与无 vDSO 的启动栈。
HWCAP/HWCAP2 目前为零。Linux ld-linux 自行解析和重定位 Linux 依赖。
其 glibc/TLS 与 XOS broker 运行库分别构建、分别锁定。

公开测试输入锁为 `tests/fixtures/mwh/dynamic_inputs.json`，包含 Ubuntu 包、所需
四个 ELF 的长度和摘要。`scripts/prepare_mwh_inputs.py` 校验包及成员后只复制选定
普通文件字节；包中的解释器软链接被固定为其已验证目标字节。本仓库不收录这些 ELF。
独立测试盘临时创建并回收，原生 MWH 无默认系统安装变更。

## 当前语义

- sys128 捕获/单次 token 恢复、受限 copy、受控页/TLS 与上下文等待机制支持显式
  多上下文目标。Linux线程消费者及其限定范围见[线程profile](mwh_linux_threads.md)。
- Linux read/pread、write/writev、close、fstat、lseek、openat 的只读绝对路径、
  newfstatat 的 AT_EMPTY_PATH 子集，access、uname、PID/TID、prlimit 查询和 getrandom。
  普通输出分别使用继承的 stdout/stderr，内部确认使用独立管道引用。
- 打开文件描述共享、别名及各阶段的就绪和等待边界见[文件描述符契约](mwh_linux_descriptors.md)。
- memfd 的整页共享映射、私有快照、封印及映射寿命见[文件描述符契约](mwh_linux_descriptors.md)。
- 私有匿名/文件 mmap、MAP_FIXED 页替换、mprotect、munmap、brk、ARCH_SET_FS。
  mmap 使用有界低地址窗口，W+X 拒绝。初始 ELF 页与后续映射均有账本；mprotect
  全段预检，页更新失败则回滚，回滚失败终止实例。文件映射 eager-copy，关闭 FD 后
  已复制内容继续存在；MAP_FIXED 重新读取文件，丢弃该页的私有修改。
- exit/exit_group 发布实际 i32 退出码；故障/撤销单独报告，完整清理子任务、FD、管道。
  未实现的 syscall 返回 -ENOSYS，并记录号码；rseq 仍明确拒绝，普通 robust_list
  的注册与有界退出清理由线程消费者处理。

## 明确的后续缺口

本片仅用于建立真正的动态执行入口。尚需推进以下可复用能力：

1. F13 的 clone/futex/普通robust 线程消费者在本组验收；exec/wait、完整信号/同步异常
   与其余线程语义继续后续模块。
2. F14 的跨进程继承、跨实例 Unix IPC 与共享映射、计时器与信号描述符。
3. Linux 文件视图：相对路径/dirfd、目录/stat 完整属性、真实 inode 身份、软链接、
   持久 home/cache/tmp 与权限；F26 应用卷接入后独立验收。
4. VM：nonfixed 地址回收/提示、共享/COW 与文件 backing 生命周期、完整 MAP_FIXED
   失败事务、mremap、madvise 和文件截断/SIGBUS。目前固定页替换中途失败会撤销实例，
   不向应用返回成功或允许应用在半更新状态继续。文件 EOF 后整页暂设 NONE，访问为
   执行域故障，尚未转换为 Linux SIGBUS。原生栈等受保留区不纳入本片页操作。
5. 网络、X11/Mobius、输入法、剪贴板及微信交互与持久化。

FD 上限256，read 每次最多4096字节，console write/writev按原生256字节上限返回
真实短写，writev最多16项，受 sys128 每 token
64KiB copy 总额约束；最大页数与进程树额度仍独立生效。匿名 mmap 分配 arena 为
0x48000000..0x50000000，堆为0x44000000..0x47000000；allocator 当前单调前进。
这些为当前实测切片的边界，现代 OS 容量目标仍由 F20+ 底座路线裁定。

## 验收

`tests/mwh_linux_elf_test.cpp` 检查 reader 的边界/溢出/W+X/重叠/解释器与路径拒绝。
`tests/mwh_dynamic_guest.py` 绑定系统、SDK、原生工具源码、Linux 输入和自有动态 VM
探针；单核/四核分别执行 true、VM 语义、echo、损坏 ELF、缺失文件、父目录路径和
再次 true，每次核对页/任务/完成记录回到基线，保留原始串口。完整微信能力依照
[初版设计](../plans/mwh_initial_design.md) 的后续模块验收。
