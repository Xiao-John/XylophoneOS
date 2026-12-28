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
受控桌面可使用 `interactium-session /bin/mwh --x11 /bin/program [args]`。此时
launcher 给 Linux 启动环境加入 `DISPLAY=:0`，只向原生 broker 授予普通窗口客户身份。
[显示连接的范围与寿命](mwh_linux_descriptors.md#显示连接)由 broker 管理。
HWCAP/HWCAP2 目前为零。Linux ld-linux 自行解析和重定位 Linux 依赖。
其 glibc/TLS 与 XOS broker 运行库分别构建、分别锁定。

公开测试输入锁为 `tests/fixtures/mwh/dynamic_inputs.json`，包含 Ubuntu 包、所需
四个 ELF 的长度和摘要。`scripts/prepare_mwh_inputs.py` 校验包及成员后只复制选定
普通文件字节；包中的解释器软链接被固定为其已验证目标字节。本仓库不收录这些 ELF。
独立测试盘临时创建并回收，原生 MWH 无默认系统安装变更。

## 当前语义

- sys128 捕获/单次 token 恢复、受限 copy、受控页/TLS 与上下文等待机制支持显式
  多上下文目标。Linux 线程及其限定范围见[线程契约](mwh_linux_threads.md)。
- [Linux 进程契约](mwh_linux_processes.md)覆盖单线程 fork、glibc 的进程形式
  clone 和 wait4。子进程共享普通文件位置、管道、eventfd 和已连接的进程内 UNIX
  套接字，独立维护私有映射与 FD 表。初始进程或直接子进程的唯一存活主线程
  可在信号处理函数外使用 execve (59) 执行私有根内绝对路径的动态 ET_DYN。
  未取得 F13-D3 v10 完整回执时，execve 返回 ENOSYS。
- [F13-D4 页视图](mwh_controlled_process_views.md)协商 v11 后，单主线程且没有待回收
  子进程时，支持 glibc [posix_spawn](mwh_linux_processes.md#posix_spawn) 使用的
  精确 `clone(0x4111)` 与独立子栈。子助手继承现驻页视图，父调用等到助手
  完成换图或退出才恢复。换图前只允许约定的文件动作、信号设置、查询、
  换图和退出，拒绝修改地址映射。通用 CLONE_VM 和多线程派生另行处理。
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

1. F13 的多线程 execve 和 fork、进程组与 rusage 等等待语义、完整 SIGCHLD
   和可恢复的同步异常帧仍待验收。
2. F14 的显示套接字、epoll 和 memfd 跨进程继承、跨实例 Unix IPC 与共享映射、
   计时器与信号描述符。
3. Linux 文件视图：相对路径/dirfd、目录/stat 完整属性、真实 inode 身份、软链接、
   持久 home/cache/tmp 与权限；F26 应用卷接入后独立验收。
4. VM：nonfixed 地址回收/提示、共享/COW 与文件 backing 生命周期、完整 MAP_FIXED
   失败事务、mremap、madvise 和文件截断/SIGBUS。目前固定页替换中途失败会撤销实例，
   不向应用返回成功或允许应用在半更新状态继续。文件 EOF 后整页暂设 NONE，访问为
   执行域故障，尚未转换为 Linux SIGBUS。原生栈等受保留区不纳入本片页操作。
5. 网络、X11/Mobius 完整协议及真实应用验收、输入法、剪贴板及微信交互与持久化。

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

## 私有 X11 连接

`--x11` 仅在有桌面委托时启用。Linux 客户使用本地显示 0，协议桥独占
Interactium 客户会话，Linux 端只见 XID。每个 broker 同时容纳一条活动连接、
一个根屏、两个直属根屏的无边框子窗口（各至多 800 × 600，24 位 TrueColor）和 16 个 GC。
连接重开会清空 XID、动态原子、属性、输入和回复队列。窗口映射时按背景色首次提交并投递所选事件，
取消映射时销毁原生窗口，重新映射时重画背景。

- 接受小端 X11.0，认证名称和数据长度都为零。身份由私有桌面委托提供。
  请求允许分片、合并和短写，单个请求最多 16 KiB，回复队列 2 KiB。
  无法确定下一帧边界的长度、错误握手或原生传输中断会关闭连接。
- 支持创建和修改窗口的背景色、无边框颜色、默认色图或从父窗口继承色图、
  位重力及有限事件掩码，映射、取消映射、销毁、几何、输入焦点查询、
  GC 前景色和背景色、ClearArea、PolyFillRectangle、
  QueryExtension 和 NoOperation。扩展查询均答不存在。未知操作返回核心错误。
  填充先裁剪并核完整工作量，单请求最多绘制四个整屏的像素。
- [ConfigureWindow](https://xorg.freedesktop.org/archive/X11R7.7/doc/xproto/x11protocol.html#requests:ConfigureWindow)
  （核心请求 12）可修改相对根屏的有符号位置、宽和高。未指定字段保留。
  宽高为零返回 Value，超出 800 × 600 返回 Alloc，非零边框返回 Match。
  根屏几何固定。仅有一个子窗口时，单独的合法堆叠模式不改变原生层级。
  有兄弟窗口时由原生激活控制层级，显式堆叠请求返回 Match，未知兄弟返回 Window。
  整个请求先校验再提交。仅移动时保留原有像素。默认 Forget 在尺寸改变时
  用当前背景重置整窗。NorthWest 保留左上交集，仅填充新露出的右侧或下侧。
  订阅 StructureNotify 的窗口在几何实际变化后收到 ConfigureNotify。映射且
  订阅 Exposure 时，每个重置的矩形再对应一条 Expose，count 表示后续矩形数。
  未映射时只修改逻辑几何。已映射时沿用同一 Interactium 对象和原生
  configure 消息，传输或重绘失败即断开。
- QueryTree（核心请求 15）返回此连接的根、父窗口和按从下到上排列的子窗口，
  包括暂时取消映射的窗口。第三个子窗口创建请求返回 Alloc。两窗各有独立的
  原生窗口、像素缓冲、脏区、帧号、事件掩码和按钮状态。图形上下文由连接共享，
  绘制目标按请求中的 drawable 定位。遮挡时合成器保留底层表面，重新露出可直接重组。
- 核心请求 16–21 支持 InternAtom、GetAtomName、ChangeProperty、
  DeleteProperty、GetProperty 和 ListProperties。68 个预定义原子使用固定编号，
  另有 32 个连接私有原子，名称逐字节区分，至多 64 字节。根与子窗口合用
  16 个属性，每项至多 1,024 字节。属性支持 8、16、32 位元素、替换、
  追加和前插。读取的偏移与请求长度以 4 字节为单位，返回剩余字节数及元素数。
  类型相符且读到末尾时才按请求删除。取消映射保留属性，销毁释放子窗口属性。
  仅在私有连接内保存窗口管理提示。
- SendEvent（核心请求 25）仅接收本连接的 ClientMessage，格式为 8、16 或 32。
  以请求目标路由，掩码为零时交给子窗口所有者，否则按事件订阅取交集。
  根窗口没有订阅者。发出的事件设置合成位和当前序列号，保留消息负载。
  收到原生关闭请求时，若目标窗口的 WM_PROTOCOLS 属性为 ATOM/32 且列有
  WM_DELETE_WINDOW，向该窗口发送带时间戳的关闭消息，由客户端处理窗口生命周期。
- PutImage（核心请求 72）接收该连接窗口上的 ZPixmap。沿用握手公布的
  24 位 TrueColor、每像素 32 位、32 位行对齐和 LSBFirst，left-pad 为零。
  GC 仅有默认复制语义。24 字节头之后必须恰有宽 × 高个四字节像素，
  每请求最多 4,090 像素。先核完整原图和资源，再按有符号目标位置裁到窗口，
  保持源行距，将 RGB 变为不透明像素。未映射或完全不可见的有效请求不提交帧。
  Bitmap、XYPixmap、其他深度和非零 left-pad 暂不支持。
- 输入覆盖 PS/2 普通键码 1–88。支持的 E0 键包括小键盘 Enter、除号、右 Ctrl、
  右 Alt、Home、End、Page Up、Page Down、Insert、Delete 和四个方向。
  按 Ubuntu 参考系统的 XKB evdev 键码传递按下与释放事件。按键的 state
  记录切换前的 Shift、Lock、Control、Mod1 及按钮状态。GetKeyboardMapping
  返回键码 8–255 的请求子区间，提供美式基础布局的普通与 Shift 两列键符，
  未映射项为 NoSymbol。GetModifierMapping 在八组中填入前四组，其余为空。完整键盘表回复
  2,016 字节。属性读取和键盘查询在接收请求前按操作保留回复队列容量。
  支持三键、PointerMotion、ButtonMotion 及前三个
  按钮各自的移动掩码。原生窗口保持按下时取得的指针捕获，越界拖动和释放
  使用相对该窗口的有符号坐标。
  通过 Interactium 的 input_state 查询已映射窗口的焦点及待处理输入。
  GetInputFocus 返回当前聚焦的子窗口，没有私有窗口聚焦时返回根。
  订阅 FocusChange 的窗口在观察到变化时收到 FocusOut 或 FocusIn。
  每轮从各原生对象至多取一个输入，两份同时取得时按输入序号投递，
  释放事件仍发给接收按下事件的窗口。焦点采样按对象进行，交错的瞬时变化可能合并。
  SetInputFocus 暂不支持。
  客体证据覆盖原版 XCB 映射、Expose、按键、矩形绘制、图像上传、窗口移动、
  缩放、指针捕获、组合键、销毁和资源回收。发行版自带的 xwud 1.0.5
  经 Xlib 打开 XWD 原图和放大图，分别由点击与 Q 键退出。
  同一 libxcb 连接还验证了两扇重叠顶层窗口的独立标题、移动与重绘、
  点击切换层级和按键目标、关闭一窗后继续操作余窗及最终回收。
  多客户、任意 X 应用、扩展、输入法与微信仍需各自的运行证据。

[矩形与输入实测](../work_log/7fea72db_mwh_x11_interactium.md) ·
[PutImage 与 Ubuntu Xvfb 像素对照](../work_log/ccfd15b4_mwh_x11_zpixmap_putimage.md) ·
[窗口调整与输入](../work_log/fe80654d_mwh_x11_configurewindow_and_pointer_capture.md) ·
[Ubuntu xwud 与 Xlib](../work_log/c6cdc080_mwh_x11_ubuntu_xwud_viewer_and_xlib.md) ·
[同连接双顶层窗口](../work_log/51db0e8f_mwh_x11_two_top_level_windows.md)
