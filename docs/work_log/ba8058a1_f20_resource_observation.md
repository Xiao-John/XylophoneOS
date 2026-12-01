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
返回非空指针时才有值。查询返回错误或成功回包形状不符时，不发布该字段的快照。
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

[客体探针](../../tests/fixtures/f20_resource_observation_guest.cpp)以 GCC 16.2.0、
Binutils 2.47.20260726、NASM 3.02 无 libc 交叉链接，复用生产 CRT、syscall 入口和
用户链接脚本。检查得到 x86-64 ELF64 ET_EXEC、入口 `0x40000000`；
SHA-256 为 `056bd2c309d6d6e748e53532b281a55263824d660031bb190a73c11f1ab18016`。
第一次链接报告工具链的 GNU-stack 提示，显式 `-z noexecstack` 后无该提示，
二进制与首次链接逐字节相同。客体执行、打包 SDK、两类 shell 和 ECS 未在本组运行。

```sh
out=$(mktemp -d)
for src in tests/fixtures/f20_resource_observation_guest.cpp src/user/arch/x86_64/syscall.cpp; do
  x86_64-elf-g++ -std=c++20 -Wall -Wextra -Werror -O2 -ffreestanding -fno-exceptions \
    -fno-rtti -fno-stack-protector -fno-pie -mno-red-zone -I src/shared/include -I src/user/include \
    -c "$src" -o "$out/$(basename "$src" .cpp).o"
done
nasm -f elf64 src/user/arch/x86_64/start.asm -o "$out/start.o"
x86_64-elf-g++ -nostdlib -static -no-pie -Wl,-z,noexecstack,--build-id=none,-T,src/user/arch/x86_64/user.ld \
  "$out/start.o" "$out/f20_resource_observation_guest.o" "$out/syscall.o" -o "$out/f20_resource_observation.elf"
x86_64-elf-readelf -h -l "$out/f20_resource_observation.elf"
```

下一步在匹配系统通过现有文件装载入口运行该 ELF。探针检查 VMA 计数变化、期限
错误仍保留其他有效观测、取消保留后页与 VMA 恢复；成功标记为
`F20_OBSERVATION_OK native_resources vma_change deadline recovery`，并返回 0。
Files、IPC、Net2 和 Mobius 服务级用量及整机压力由后续 F20 模块验收。
