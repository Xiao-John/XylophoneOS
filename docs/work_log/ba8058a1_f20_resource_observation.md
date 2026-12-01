# ba8058a1 · F20 用户态资源观测

基线 `78c772ad1113496bb3fcb904e8f93dca6a393e74`。新增
[`xos/resource_observation.hpp`](../../src/user/include/xos/resource_observation.hpp)，
为原生 C++ 客户端收集调用者自己的资源观测。普通及线程 SDK 沿用现有头文件复制规则。
本次没有增加 syscall、wire 格式或权限。

`xos::sdk::collect_resource_observation(deadline_ns)` 依次使用现有 SDK 查询：

| 字段 | 含义 |
|---|---|
| `limits` | [sys21 mode 1](../contracts/resource_capacity.md) 的系统准入上限和调用者页／线程用量。 |
| `vma` | [sys67 operation 6](../contracts/virtual_memory_areas.md) 的调用者 VMA 配置、记录数和逻辑映射字节。 |
| `budget` | [sys87 mode 5](../contracts/process_tree_budget.md) 的最新继承域用量及调用者归因。无域是合法的观测结果。 |
| `caller` | [sys90 resources](../contracts/native_observation.md) 的调用者资源用量、身份及观测时间区间。 |

每个字段独立提供 `state()` 和原 SDK 查询返回值 `result()`。只有 `get()`
返回非空指针时才有值，指针仅在对应命名快照的生命周期内有效。查询返回错误或成功回包形状不符时，不发布该字段的快照。
旧内核的 sys21 短回包由已有 wrapper 拒绝，仍尝试其他独立查询。
sys90 的有限绝对单调期限只应用于该查询。已知的 PID 和映像代次用于约束
允许核对身份的样本。各条样本顺序取得；组合结果没有全局原子性，也不提供物理余量、
其他服务额度、系统级实时总量或资源预留。只读查询仍可能需要正常的 COW copyout。

## 检查

[宿主夹具](../../tests/fixtures/f20_resource_observation_host.cpp)使用真实观测头和
SDK 内联包装，只替换进入内核的 syscall 边界。Apple Clang 21.0.0 普通与
ASan/UBSan 两轮均通过。覆盖 v1 请求、独立成功／失败、旧 sys21 短回包降级、
回包缺陷、身份与期限检查、无预算域和有效的零用量。

```sh
out=$(mktemp -d)
c++ -std=c++20 -Wall -Wextra -Werror -I src/shared/include -I src/user/include \
  tests/fixtures/f20_resource_observation_host.cpp -o "$out/f20_resource_observation_host"
"$out/f20_resource_observation_host"
c++ -std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I src/shared/include -I src/user/include \
  tests/fixtures/f20_resource_observation_host.cpp -o "$out/f20_resource_observation_host_sanitized"
"$out/f20_resource_observation_host_sanitized"
```

## 普通 SDK 导出与客体复验

[客体探针](../../tests/fixtures/f20_resource_observation_guest.cpp)和
[运行入口](../../tests/f20_resource_observation_guest.py)编译、启动并检查普通 XOS
镜像，使用安装生成的 SDK 头和归档。首版探针 `a521e7c7` 使用源码树头，
在普通 SDK 单独编译时发现 `thread_core.hpp` 仅供线程 SDK 使用。最终探针
改用普通 SDK 已导出的 `thread_abi.hpp` 和现有单调时钟 syscall，再重新构建
系统并运行。失败的首次 SDK 编译未进入客体。

```sh
python3 scripts/build.py --output-dir build/f20_exported
python3 tests/f20_resource_observation_guest.py --system build/f20_exported \
    --output build/f20_observation_guest
```

| 输入或结果 | 实测值 |
|---|---|
| 工具链 | GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02 |
| 模拟器 | QEMU emulator version 11.1.2，本机版本，低于锁定的 11.1.3 一个补丁版本 |
| 系统构建 ID | `c3181980b3cf9fed` |
| 系统清单 SHA-256 | `1aea3f2f5482a41e42661516fbe42de4493c90a9cc59f7f9ea86937ccd3ecbea` |
| 普通 SDK 清单 SHA-256 | `1eac45f68abdb782c743b5b0390132faaa007d1131af3ce787a2805b85c3e357` |
| ISO SHA-256 | `eadae4d7d4662d3466a15b8e20875eacd001b5a90fe83d6f867180cd6a6ad2f7` |
| 实际探针 ELF SHA-256 | `fe537b980d2ad537a3f2aeecbf5e494afeb3054b839f7be5abd9be010e0095e3` |
| 两次执行 | `xsh exec-file` 均见完整 PASS 标记且退出 0。每次前后空闲页／任务／完成记录均为 `(129479, 3, 1)`。 |

两次执行均观测了实际 VMA 保留变化，sys90 已过期限时其余查询仍可返回，
解除保留后页和 VMA 恢复。运行器在执行前后复核系统清单列出的源码和产物以及
探针、观测头和运行器摘要。普通 SDK 导出的头与源字节一致。本轮目标为内部
freestanding 夹具，未用 dash 重复执行。ECS、完整线程 SDK 运行、服务端 Files、
IPC、Net2、Mobius 容量及整机压力仍待后续 F20 验收。
