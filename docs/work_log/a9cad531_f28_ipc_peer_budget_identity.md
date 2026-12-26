# F28 authenticated IPC peer budget identity

2026-12-06。F28 用户态网络树额度需要全部祖先预算身份：只取得 PID 或最近一个
域会使子进程另建小域后绕过外层额度。本模块提供既有 IPC 对端的只读认证快照，
网络连接、计费、错误恢复策略仍由用户态服务实现。

## 已完成

- sys84 新 action 4 `query_peer_budget`；独立共享头定义 version 1、288-byte
  `ipc_peer_budget_snapshot`。原 action 0–3 与原 PID 查询保持。
- generic endpoint 创建时记录双方 image generation。新查询要求真实参与者、
  当前映像和仍存活对端；按稳定 ID 升序返回对端 `budget_mask` 的全部域，包含
  fork/exec 继承的祖先域。count=0 不虚构新根，最多32域，不返回内核表槽。
- 全零输入约束、越界/失效/缺域/重复域拒绝、成功前不写回；SDK 包装器失败时
  保持原输出。未改预算额度、授权、生命周期、syscall 编号或既有 wire。
- ABI 登记、端点契约、SDK 文档和两个 SDK 共用的 endpoint manifest 同步。
  依赖此认证的服务在旧内核 invalid 时拒绝，不能回退到消息自报身份。
- 既有 native `ipc_endpoint_probe` 加入 live peer query、保留字段拒绝和撤销后
  输出保持；阶段整合镜像会运行该程序及网络服务的树耗尽/恢复场景。

## 定向证据

```sh
python3 tests/ipc_peer_budget_host.py --sanitize --output "$XOS_PEER_BUDGET_EVIDENCE"
```

宿主 GCC14.2、ASan/UBSan **PASS**，三个行为组：

1. 两侧/两个方向认证、无域、嵌套祖先不丢失、复用表槽的稳定排序及32域边界。
2. 输入版本/大小/身份/保留字段、读写地址、第三方/非generic/过宽 token 拒绝，
   缺失域/非法 mask/重复稳定 ID 拒绝，内核与 SDK 输出均保持。
3. building/dead/free/closing/replacement 对端和双方旧代次拒绝；生产撤销函数
   删除整对端点；同 PID 新映像重连获得新 token/代次，close 后查询失效。

runner 提取未改写的生产创建、sys84 分派、撤销和查询函数；宿主仅替代地址空间、
进程库存和等待唤醒边界，不把它记为客体或真实 fork/exec 验收。初版夹具的宽
提取签名误匹配前置声明，收窄到完整函数定义后重新编译并通过；生产代码未为
夹具增加分支。

锁定 SDK GCC16.2 对 `src/user/programs/ipc_endpoint_probe.cpp` 的 freestanding
对象编译 **PASS**，使用 `-Werror -Wconversion -Wshadow -fno-exceptions -fno-rtti
-nostdinc++ -mno-red-zone -mgeneral-regs-only` 及当前共享/SDK 头。
`git diff --check` 与定向公开路径检查通过。构建与宿主报告在源码树外，不提交
机器路径或生成产物。

## 资格边界与下一步

独立模块 **guest not_run**：不能由 host fixture 推导真实内核启动或网络树额度
已经完成。F28 服务模块对全部域同时计费，无域主体使用共同保守组；最终统一
镜像运行实际 fork 家族耗尽、无关树继续通信、释放后恢复，以及原 endpoint
probe。阶段整合前若修改生产源码/SDK，须重新记录对应构建身份；旧报告不改绑。
