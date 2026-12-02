# e619335f F20 Mobius 服务端资源观测

基线 `78c772ad`。从真实 Interactium 准入表、会话表、窗口表、drawable 池
及输入环队列读出占用与上限。独立记录桌面／应用授权、协议会话、窗口记录与
drawable 池的容量拒绝，以及输入队列的挤出。只读接口取样无需分配；客户端
鉴权、失败码、窗口协议与桌面控制协议保留现有行为。队列挤出可能含 resync，
所以不能用它推算唯一丢失事件。详见[专项契约](../contracts/mobius_multiwindow.md#producer-local-f20-resource-observation)。

[准入回归](../../tests/interactium_admission_test.cpp)覆盖预 hello 附着和
已握手会话的区分、两种授权配额用尽、排除重复和越权、超时、撤销及复用。
[多窗口回归](../../tests/mobius_multiwindow_host.cpp)覆盖四个协议会话、
八个 drawable、单客户端窗口配额、跨客户端池耗尽、几何错误和越权不改变
压力状态、64 项队列饱和、排空 resync、连接关闭和精确占用恢复。

## 实际验证

Apple Clang 21.0.0 在宿主用生产源码运行 admission、control、model、
transport、demo 和 multiwindow 六组夹具，普通和 ASan/UBSan 各六组通过。
admission 验证 7 组，control 12 组，demo 4 组，multiwindow 241 项断言。
首轮 Apple Clang 对既有夹具的 unsigned-to-signed 隐式转换报错。
这里保留代码原样，仅本机宿主命令增加 `-Wno-sign-conversion`；
随后补齐稀疏检出的 demo 依赖并重新执行六组。LeakSanitizer 未运行。

```sh
out="$(mktemp -d)"
for mode in ordinary sanitize; do
    flags=()
    if [[ "$mode" == sanitize ]]; then
        flags=(-fsanitize=address,undefined -fno-omit-frame-pointer)
    fi
    for test in interactium_admission_test interactium_control_test interactium_model_test \
        interactium_transport_test interactium_demo_host_test mobius_multiwindow_host; do
        units=(src/user/interactium/{service,window_manager,dispatcher,service_loop}.cpp)
        if [[ "$test" == interactium_control_test ]]; then
            units=(src/user/sdk/launch_control.cpp)
        fi
        exe="$out/${test}_${mode}"
        clang++ -std=c++20 -Wall -Wextra -Werror -Wconversion -Wno-sign-conversion -Wshadow \
            -Isrc/shared/include -Isrc/user/include "${flags[@]}" "tests/$test.cpp" "${units[@]}" -o "$exe"
        ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 "$exe"
    done
done
for source in src/user/interactium/{service,window_manager,dispatcher,service_loop}.cpp \
    src/user/programs/interactium_service.cpp; do
    x86_64-elf-g++ -std=c++20 -ffreestanding -nostdinc++ -fno-exceptions -fno-rtti \
        -mno-red-zone -Wall -Wextra -Werror -Wconversion -Wshadow \
        -Isrc/shared/include -Isrc/user/include -fsyntax-only "$source"
done
```

交叉语法检查使用 GCC 16.2.0，五个编译单元通过。未构建系统镜像，未运行
QEMU、ECS 或容器。独立宿主产物峰值低于 4 MiB，稀疏工作树低于 1 MiB。

当前观测接口供服务内部取样。外部采集应在单独登记后使用现有桌面 owner 的认证链路，
独立验收读权限、控制器失效、背压和客体恢复。当前证据覆盖生产计数与状态机，
尚无对运行中桌面的外部读取。
