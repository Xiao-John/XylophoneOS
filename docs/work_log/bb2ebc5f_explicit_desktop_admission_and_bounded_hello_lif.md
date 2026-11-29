# bb2ebc5f Explicit desktop admission and bounded hello lifecycle

## 修复范围

Interactium 原先把任意命名连接的非零对端 PID 当作桌面准入，尚未完成 hello
的连接也会占用客户端槽位。本次在用户态加入独立的私用控制协议，复用现有
sys81、sys90 与 loader 的 `prepare_child`，不增加内核 syscall 或 sys88 操作。

受信 controller 在子进程首次运行前登记 PID 与镜像代次。显式会话 launcher
与普通 GUI 应用分别授予；GUI 应用没有注册其他 PID 的通道或子启动权。控制
域结束、镜像替换或委派者失效会撤销其授权与窗口输入，重新登录建立新域。
未授权连接在占槽之前关闭，合法连接仍受单 PID 配额和有界 hello 期限约束。
桌面保留槽与独立控制通道避免管理操作依赖客户端完成 hello。

窗口激活由一次显式启动许可和真实指针点击控制。后台客户端不能靠反复
创建全屏窗口或发送 focus 请求覆盖另一应用的当前窗口。旧有窗口所有权、
帧暂存、按键归属及清理规则继续使用。

## 入口与兼容

`interactium-run` 明确启动一个 GUI 镜像；`interactium-session` 明确授予非 GUI
launcher 管理通道。Aurora、SSG 和 Pumpkin 启动路径使用相应控制回调。
普通 exec、exec-driver 和 Dash 不自动继承桌面权力；客体脚本保留其拒绝对照，
合法 GUI 测试改用显式入口。终端原有启动限制保持。

控制初始化只在 compositor 已可运行后发送，因为内核不接收发往 building
进程的 IPC；非阻塞控制等待遵循 would_block 语义。动态 launcher 的 READY/ACK
通过显式 SDK 组合选项使用既有 extended 通道预算，不借用终端句柄字段。

## 验证与交付边界

定向宿主回归覆盖生产准入、控制器、生命周期、窗口策略和现有传输模型，并
使用普通与地址/未定义行为检测模式复验。内核陷入边界的宿主模型不等于
实际客体资格；独立复核发现的等待、building 收件者和动态通道组合差异已经
修正模型与生产路径，并重新验证。旧的开发回执保持私有，不能作为新语义的
当前通过证据。

匹配 SDK 的完整构建、真实桌面输入、动态 launcher、Pumpkin 注销/重登仍须
整合客体门禁确认。原始安全报告、原始日志、完整本地验证记录未纳入公开
材料。本记录只说明修复与验证范围，不重新绑定历史报告。

实现协议、固定预算、启动命令及复核入口见
[显式桌面准入](../contracts/desktop_admission.md)；窗口协议见
[Interactium](../contracts/interactium.md)；管理登录见
[Pumpkin 用户登录](../contracts/pumpkin_user_login.md)。
