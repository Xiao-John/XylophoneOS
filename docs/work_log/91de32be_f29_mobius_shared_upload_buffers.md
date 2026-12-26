# F29 · Mobius shared upload buffers

## 范围与接口

基线 `db1b0faffe07fff274a3868d7962276722365b78`（#558），图形 G1 模块。
新增实际共享上传通路，使用既有 sys88 grant、单次接收同意和局部释放/全对象
撤销；没有新增 syscall 或内核机制。wire v1 显式协商 hello bit0，追加用户态
op15/16/17；16-byte binding 与 56-byte shared tile 登记在 ABI 表和专项契约。
旧零能力客户端继续 copied tiles，无保留字段复用。

修改范围：共享 wire/client 头，Interactium dispatcher、service loop、client gate，
新 shared-buffer 接口与 sys88 后端，实际服务程序，ordinary/threading 共用的
`interactium_manifest.py`，现有独立 SDK probe 和新增定向宿主夹具。probe 的显式
output 可位于源码树外，拒绝覆盖源码树；不再强迫产物放回工作树。

## 行为与生命周期

每已准入会话最多一件 64 KiB upload grant，服务映射 read、client 权利仅3；
client 无 manage/delegate，不能撤销服务正读取的页。服务将请求范围单次复制到
64 KiB 私有 snapshot，再完整验证 tile 几何、frame serial、长度和预乘 alpha，
最终写私有 staging；后续客户端写入不能改变已验证帧。既有 commit/cancel 与
从实际写入推导 damage 的机制保持，shared 上传不是零拷贝 scanout。

正常SDK先释放本地holder，再发送op17。服务用manage close撤销对象，防止客户端
保留旧holder后重复分配耗尽全局表。pin busy保留该retiring对象、原owner和slot，
停止snapshot，每事件循环只重试一次；同owner无法换slot重连累积新对象，其他可用
slot继续服务。成功撤销后旧token不能选择新对象。会话异常断开/控制撤销同样进入
retiring；SDK失败后停止写映射并清理，尚未完成的授权回执或holder保留可重试状态。

此映射自API起就是可撤销的会话上传对象；超期裸访问可以fault。服务异常退出遵守
原kernel引用清理，仍存活的client holder由SDK或client退出归还，不声称透明长期映射。
没有改写原grant契约或旧客体资格。

## 已运行验证

工具：`g++ (Debian 14.2.0-19) 14.2.0`。
使用 `-std=c++20 -Wall -Wextra -Werror -Wconversion -Wshadow`，
`-fsanitize=address,undefined -fno-omit-frame-pointer`，直接链接生产
`window_manager.cpp/service.cpp/dispatcher.cpp/service_loop.cpp`。输出在树外。
ASan `detect_leaks=0:halt_on_error=1`，UBSan `halt_on_error=1`。

- `tests/mobius_shared_buffer_host.cpp` 通过：真实后端/dispatcher之上仅模拟sys88
  返回，核对创建/映射/委派权利、未同意/映射失败回滚、64 KiB tile、跨会话token
  拒绝、范围/alpha负向、共享页修改不影响staging、pin busy保留再回收、32次
  acquire/release不积累旧对象、会话退出独立回收。marker：
  `MOBIUS_SHARED_BUFFER_HOST_PASS protocol_snapshot_revoke_recovery=1`。
- `interactium_model_test` 通过；`mobius_multiwindow_host` 通过，259 checks。
  两者覆盖原copied协议、输入、部分帧/取消/损伤合成/resize/退出路径。
- 服务程序与独立SDK probe的freestanding严格编译语法检查通过。
- `git diff --check` 与公开路径检查通过。

宿主模型不证明真实页表权限、设备输出或guest回收。真实probe已增加显式shared
模式与 `shared-lifecycle`：24轮真实授权/映射/release、client manage拒绝、保留
旧holder的全对象撤销。下一步与G2公平容量和PCM同版源码/SDK/镜像运行定向客体，
结果另记；本记录发布时guest尚未运行。LeakSanitizer未运行，无性能/长压力声明。

## 交接

G1实现就绪后独立PR。继续G2：保证每会话首窗drawable容量、空闲借用与退出归还，
并在最终匹配镜像上验证多应用、后台工作者、输入/合成/共享buffer和独立退出。
用户态PCM由并行音频模块提供，未用PC Speaker或本宿主模型替代。
