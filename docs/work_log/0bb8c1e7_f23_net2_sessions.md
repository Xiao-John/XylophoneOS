# 0bb8c1e7 · F23 Net2 普通会话容量（进行中）

## 认领

基于主线 `8fb1afc1`，本线单独处理用户态 Net2 普通认证会话由 4 扩至 8、
相应服务端容量和兼容及测试。认领范围为 `src/user/network/`、
`src/shared/include/xos/net_service_abi.hpp` 中会话容量声明、Net2 客户端
受影响的兼容逻辑与测试，以及 `docs/contracts/net_service_v2.md` 和本记录。
暂不修改 `docs/state.md`；多线共同状态由主协调者汇总。IPC handle profile 由
另一线负责；本线不改 kernel、IPC ABI、共享 IPC 头或该线的占用范围。

保留 Net2 v2 wire、旧 op19 readiness page 的 128 字节布局与每会话 2 连接。
旧 C++ 客户端把 configuration 中真实未退休 DNS tickets 超过 4 视为非法：
服务端必须实际限制同时未退休 ticket 到 4，不能截断返回值。先核服务双通道、
每进程 IPC handle、grant 和共享映射上限；只有具备明确资源闭环才能交付。
增加会话不会自动保证每个会话可同时持有连接或 readiness 页面，须证明实际边界
并如实记录限制。没有新增 syscall 或业务专用内核 ABI；若设计需要变更公共
wire/能力字段，先登记和协调再实现。

仅宿主定向检查与独立构建目录，源码树上限 128 MiB、无容器；系统构建或
客体验收前与主协调者协调。该记录是认领，不声明已实现或验收。
