# 用户态只读页提供者 v1

F22 首段让一个原生用户进程读取另一个用户进程提供的私有页面。内核持有区间、
进程代次、端点和故障续体；页提供者绑定内容身份并取得字节。Files 实现可持有
同一个 op34 内容 pin，从源对象定址读取并给末页补零。内核接口不接收路径、
文件描述符、inode 或 ELF 元数据。

## 建立绑定

IPC v1 `endpoint_create` 的 flags bit 0 选择页故障端点，其余位为零。由端点
所有者持有 receive、manage、delegate 权限。采用完整 `0xf` 初始 rights，
但普通 IPC call 禁用于这种端点。按现有 action 25 的受让同意，将仅含 call
权的一份句柄委派给另一个单线程映像。接收、管理和再委派权留在页提供者。

sys67 的 arg2、arg3 均为零。op8 `map_pager` 使用 64 字节、8 字节对齐的记录。
成功返回地址，并消费受让的 call 句柄。失败保留该句柄，便于更正参数后重试。

| 字节偏移 | 类型 | 字段与值 |
| --- | --- | --- |
| 0, 4, 8, 12 | u32，各一项 | version=1，size=64，operation=8，flags=0 |
| 16, 24 | u64，各一项 | address，length。address=0 由内核选址，其余精确且非覆盖。地址和非零长度都按 4 KiB 对齐。 |
| 32, 40 | u64，各一项 | 受让的 endpoint handle、非零 backing cookie。cookie 由页提供者与客户端约定。 |
| 48, 56 | u64，各一项 | 单次故障最长等待纳秒数，范围 1 到 30,000,000,000；reserved=0。 |

绑定占一个非匿名 VMA 片段，映射为用户可读、不可写、不可执行。装入该 VMA 时
零驻留，受现有地址、片段及进程额度约束。一个页故障端点只能绑定一个映像的一段
区间。单线程客户端可用独立端点建立多段映射，各段分别保存驻留计数。绑定前双方须分别为单线程，
且角色不兼任。持有特殊端点或此类 VMA 期间，
拒绝新的线程配置及 fork，包含既有 fork 准备记录的提交。页提供者持有专用端点时
也拒绝 exec；客户端成功换映像会拆除绑定。

## 交付与完成故障

CPU 的用户态未驻留数据读请求才会入队；写、取指和权限故障走现有终止路径。
冷页作为 syscall 输入或输出时继续返回地址错误；先用 CPU 读取后可供内核读入。
挂起时保存原故障帧的全部寄存器，成功时重试原指令。每个绑定最多一个未完成的
故障，使用 IPC v1 现有 pending call、receive 和 wait set 池及其容量限制。

接收使用原 IPC v1 delivery，label=1，payload 32 字节。起始为两个 u32 version=1、
size=32，随后是 u64 backing_cookie、page_index、deadline_ns。页号从区间首
页的 0 开始，期限为绝对单调纳秒值。badge 和一次性回复 token 通过现有 delivery
头交付。故障 token 只接受 page supply，普通 IPC reply 不能消费它。

sys88 action 28 `pager_supply` 无输出，arg2 指向 8 字节对齐的 48 字节记录，
arg3=0。偏移 0 为现有 16 字节 IPC 头（version=1、size=48、reserved=0）。
偏移 16 和 24 分别是 u64 token、source，偏移 32 和 36 为 u32 disposition、
reserved0，偏移 40 为 u64 reserved1。保留字段为零。disposition=0 用当前
页提供者已驻留的整页私有 RAM，source 须按页对齐。disposition=1 明确终止
客户端原故障，source=0。

提交前核对 token 类型、提供者、客户端进程及映像、VMA 代次、页地址、未驻留叶项和
期限。成功供页才为客户端按现有进程与子树预算计一页，由内核复制并发布独立 R+NX
叶项。验证或分配失败不发布叶项，不污染其他故障；源页错误和内存不足后，可在原
期限内重试或明确失败。普通回复、别的接收者及迟到回复无法完成此故障。失去提供者、
到期及显式失败均按原故障记录结束已挂起客户端，资源可回收。

## 解除与兼容

sys67 op9 `unmap_pager` 沿用 64 字节 `vm_request`。以 address、length 精确
定位完整区间，其余操作字段和保留字段为零。部分解除及通用 commit、protect、
decommit、unmap 不能修改该区间。完整解除关闭所选区间的专用端点。客户端退出
或成功换映像关闭原映像的所有绑定。提供者正在接收时收到 `closed`，等待集保留闭合事件，之后
用原端点句柄接收会得到 `invalid_handle`。这些终态触发关闭 pin，包括从未读页的
映射。端点关闭先断开相符的双向绑定，再作废待完成 token；拆绑定无需再次关闭端点。
提供者先死亡或撤销时，已发布的私有页保留至客户端清理，后续冷页按原故障结束。
该区间继续计入 VMA 和驻留。已经归还的 IPC 端点可服务其他绑定。

旧内核拒绝未知 sys67 操作为 `vm_error_invalid`，拒绝专用端点 flag 为
`invalid_argument`，对 action 28 返回 `unsupported`。普通 IPC 端点、既有
sys67 操作及特性查询保持原行为。可写文件映射、全局页缓存、COW 和写回另行在
F22、F26 的文件代次与持久化契约下交付。

首轮原生客体已覆盖真实 CPU 读取与补零、权限拒绝、无效源页、超时、进程退出、
冷解除映射和驻留页存续。[验证工作记录](../work_log/8e3ca6b9_f22_native_file_pager.md)

多段原生客体验证两套提供者分别供页和释放。旧单映射内核通过已有
`vm_error_busy` 拒绝第二段，原绑定和第二份受让句柄保留。
[多段验收记录](../work_log/c4dd3a90_f22_multiple_file_pagers.md)

## Files 内容 pin 与原生页缓存

原生 SDK 的 `xos::file_page_cache::mapping` 供单线程、可构造子进程的调用者使用。
由 `libxos_loader.a` 提供实现。安装目标为 `/usr/bin/file_page_cache`，
发布工作盘可传入 `scripts/package_release.py --extra-elf file_page_cache=<artifact>`。
产物为构建清单中的 `user_file_page_cache.image.elf`。调用者提供与已安装程序
匹配的镜像长度和 SHA-256。帮助程序由现有 verified spawn 加载。

一次建立最多四段，使用精确字节长度和页对齐文件偏移。调用者转交已持有的打开
描述。帮助程序以 Files op34 获取独立不可变 pin，随后关闭转入的描述。每段
发布前检查范围在 pin 的长度内。同一 source handle 可授权多段并共用同一 pin。
通道从 owned building 子进程构造，使用 sys81 校验对端、创建者和方向。VMA 和
观测各自经现有 IPC 单次同意委派。启动失败撤销已建立的映射并回收子进程。

每个帮助进程最多有八个可选 4 KiB 缓存页。缓存键包含同一 pin 下的页偏移与
本段允许返回的字节数，短末页清零。缓存使用先进先出，缓存未命中时先通过固定
scratch 页供页，内存充足才保留缓存副本。供页资源不足时可释放一页缓存并在
原 token 的期限内重试一次。缓存命中前验证原 Files 端点仍有效。缓存项在最后
一个相关区间解除后失效，pin 也随即关闭。客户端地址空间继续使用每个 VMA 的
私有驻留页。各子进程之间的共享物理页和持久写回仍按文件代次契约推进。

观测只给持有私有 call 句柄的启动者，报告命中、未命中、缓存填充、替换或压力
逐出，以及当前驻留缓存页数。最后一个映射关闭后，帮助程序退出，
`mapping::close()` 回收任务完成记录。
