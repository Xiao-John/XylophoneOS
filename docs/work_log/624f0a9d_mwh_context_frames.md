# F13-C1：受控上下文保存现场

状态：进行中；基线 main `4c5ff4ee`。本组补齐指定 broker 对已 delivery
上下文的完整用户现场读取与校验恢复，供后续用户态信号帧使用。

## 协作占用

- 主 agent：`src/shared/include/xos/execution_domain_abi.hpp`、
  `src/user/include/xos/execution_domain.hpp`、内核 `execution_domain.inc` 与
  新增架构现场 helper、SDK 登记、专项契约、本记录和最终串行构建/客体验证。
- fixture agent：认领后负责 `tests/fixtures/mwh/domain_probe.cpp`、新增
  `context_frames.S`、`context_frames_broker.hpp` 与 `tests/mwh_execution_domain_guest.py`，
  只修改夹具和 runner。
- signal review agent：`tests/mwh_context_frames_host.cpp` 与
  `tests/mwh_context_frames_host.py`，直接消费生产helper的host/sanitizer检查。
- mechanism review agent：只读审查权限、owner 唤醒与失败边界。

## 接口认领

sys128 operations21–23、独立 v4/128-byte 查询、v1/768-byte x86-64 现场；
完整形状、身份、权限、验证与回滚见
[契约](../contracts/mwh_context_frames.md)。旧查询/操作布局保持各自版本。

## 验证计划

直接包含生产验证 helper 的 host/sanitizer 边界检查；实际单核与四核 guest
执行寄存器/TLS/x87/XMM 往返、受控改址、非法输入后重试、单次 token、
未发布上下文回滚与退出回收；回归既有受控上下文/等待及真实 glibc pthread。
结果、源码与系统/SDK 身份待实际运行后追加。

## 后续范围

Linux 信号号、pending、sigaction/掩码、signal frame 与 sigreturn 留在用户态。
异步捕获纯计算或已 parked 上下文，以及受控 fork/exec/wait，继续各自独立模块。
