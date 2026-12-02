# d1357f90 F20 Mobius owner 资源读取

接口基线为 #490 合并点 `70890fc7`。Mobius 生产者提交 `2039b349`
对应 #491，基于登记点的等价提交为 `75d80c72`。
版本 1 的 owner control operation 6 返回 96 字节当前快照，包含单调时刻
及 grant、attached grant、session、window、drawable、pending input 占用与额度。
Xsh 使用 `interactium-resources` 读取。取样在 Interactium 用户态事件循环执行。

仅当前经过认证的桌面 owner 被授权。launcher 收到 32 字节拒绝，
无服务时 SDK 返回状态错误。旧控制请求仍收到 32 字节响应。
客户端在同一查询期限内复核双方映像身份、消息格式及序号，随后发布完整值。
拒绝、超时和畸形回复保留调用者此前的快照。详见
[桌面控制契约](../contracts/desktop_admission.md#owner-resource-snapshot)和
[Mobius 生产者计数](../contracts/mobius_multiwindow.md#producer-local-f20-resource-observation)。

## 宿主验证

Apple Clang 21.0.0 实际运行 admission、control、model、transport、demo 和
multiwindow。普通与 ASan/UBSan 各 6 套通过，control 含 18 组。
覆盖真实饱和与回收的生产者计数、已认证 launcher 直接发包的服务端拒绝、旧 32 字节
错误、旧 owner 的 56 字节通道、损坏回复、收包后映像变化和已到绝对期限的回复。
LeakSanitizer 未运行。GCC 16.2.0 对 Interactium 服务和客体探针的
freestanding 目标语法检查通过。

```sh
out="$(mktemp -d)"
for mode in ordinary sanitize; do
    flags=()
    if [[ "$mode" == sanitize ]]; then
        flags=(-fsanitize=address,undefined -fno-omit-frame-pointer)
    fi
    for suite in interactium_admission_test interactium_control_test interactium_model_test \
        interactium_transport_test interactium_demo_host_test mobius_multiwindow_host; do
        units=(src/user/interactium/{window_manager,service,dispatcher,service_loop}.cpp)
        if [[ "$suite" == interactium_control_test ]]; then units+=(src/user/sdk/launch_control.cpp); fi
        binary="$out/${suite}_${mode}"
        clang++ -std=c++20 -Wall -Wextra -Werror -Wconversion -Wno-sign-conversion -Wshadow \
            -Isrc/shared/include -Isrc/user/include "${flags[@]}" "tests/$suite.cpp" "${units[@]}" -o "$binary"
        ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 "$binary"
    done
done
```

目标测试覆盖 800×600 客体显示和真实控制通道。测试入口为
[新版多窗口验收](../../tests/mobius_multiwindow_guest.py)，使用匹配系统导出的原生
SDK 构建[探针](../../tests/fixtures/mobius_multiwindow.cpp)。

## 真实客体验收

从 `f9cd02b17c5f4401721027f99edf05ae25f4bf93` 导出一次独立源码目录。
GCC 16.2.0 编译普通系统及同一 SDK 的无 libc 探针。QEMU 11.1.2
以 TCG、1 vCPU、512 MiB 客体内存和 512 MiB 稀疏测试工作盘运行，通过全部
18 项。输出目录实际采样峰值 122,912 KiB，技术线稀疏工作树低于 1 MiB。
Xsh 命令在其原生入口验证。dash 无对应内建。另一个线程 SDK、实体 ECS、
物理 GPU、长时间压力与 SMP 未运行。

```sh
python3 scripts/build.py --output-dir build/f20_mobius_system
python3 scripts/build_mobius_multiwindow_probe.py --sdk build/f20_mobius_system/sdk \
  --output build/f20_mobius_fixture
XOS_QMP_TRANSPORT=pipe python3 tests/mobius_multiwindow_guest.py \
  --system build/f20_mobius_system --fixture build/f20_mobius_fixture \
  --output build/f20_mobius_guest
```

| 结果 | 实际值 |
|---|---|
| 系统 build ID | `caa8d2534cd72fa4` |
| 系统 manifest SHA-256 | `7ec2675e8b7dbdc1f21f541b5a5640d21b3707f80792a4fa0863bbcbe3fbf7e1` |
| ISO SHA-256 | `87f4ccde1db8d31b339db3e77c2ef1ecfdf1819b3ebb30b1cbc87a3601e724ac` |
| SDK tree SHA-256 | `ca227cdd8d755a3f2c0739add6f10544ae46605ff161aeded49139d35d541ad6` |
| 探针 ELF SHA-256 | `9d14ab7c488a9d8b4f7b9737874f17da9f039008faf8dc9503c6004d593ef942` |
| 探针回执 SHA-256 | `19f022374ace0c27f49de2756f1c57d9de1b914f94bc37e9bd72cfc5877c2f0d` |
| 客体回执 SHA-256 | `bbf5db56ed40c110d7cad5be52d417d0f033571791e5d2732e952fa74b7fd7c8` |

owner 实测窗口 8/32、drawable 8/8，第九个窗口按既有配额拒绝。
终止客户端后 attached、session、window、drawable 回到零，未使用的 grant
仍占 1/4，之后 owner 发起另一次授权前清理这条已退出客户端的记录。
两应用同时运行时，已附着授权、已建立会话和 drawable 的总占用均为 2。
委派 launcher 用真实通道直接发送查询，收到 32 字节权限拒绝。
服务退出时命令报告不可用，新服务回到零占用。全局资源
在运行前后均为 `(129558, 2, 0)`。既有渲染、键鼠、跨进程隔离、
服务恢复等验收同时通过。
