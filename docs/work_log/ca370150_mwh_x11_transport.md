# ca370150 MWH X11 transport 和桌面委托

2026-12-27，基线 `ad6aca116ad0`。分工见 [state](../state.md)。本组覆盖启动委托、
Linux 流到原生桥的传输以及等待与回收。桌面协议、原生窗口与客体验收由整合组负责。

## 实现

- `src/user/mwh/launcher.cpp` 和 `runtime.hpp` 增加显式 `--x11`、Linux 启动环境
  和私有启动消息。launcher 采用父进程的既有桌面委托，串联确认管道准备和
  broker 的普通窗口客户授权，失败与退出均回收授权。
- `linux_display.hpp`、`x11_bridge.hpp`、`broker.cpp` 连接显示 0 的路径地址和
  抽象地址，按 broker 实例限制活动连接。只在显示活动期间为等待设置 10 ms
  的取样上限。原生桥返回短计数、暂不可用或断开，broker 据此更新环形队列和就绪状态。
- `linux_descriptors.hpp`、`linux_socket.hpp`、`linux_pipe_vectors.hpp` 和
  `linux_threads.{hpp,cpp}` 复用本地流、描述引用和阻塞等待，增加流式 readv/writev、
  外部就绪通知和最后引用回收。接口范围见[描述符契约](../contracts/mwh_linux_descriptors.md#显示连接)
  与[动态 profile](../contracts/mwh_dynamic_profile.md)。沿用既有内核 ABI。

## 验证

Python 3.12.15、Apple clang 21.0.0。宿主使用 ASan 和 UBSan。以下命令共通过
103 项，依次为 5、6、6、10、5、58、3、3、7 项。

```sh
for test in socket message pipe epoll seqpacket threads descriptors eventfd memfd; do
    python3 -B "tests/mwh_linux_${test}_host.py" --sanitize || exit 1
done
```

线程夹具在原生桥接口处模拟远端，覆盖地址拒绝和连接失败恢复、附件拒绝、
槽位耗尽、最后引用、半途短写和环回绕、已停驻向量和 FD 复用、阻塞 poll 与 epoll、
重复 ET 通知、复制故障保留队列，以及 EOF 和重连。测试时的 SHA-256 如下。

- `src/user/mwh/linux_display.hpp` 为 `7ef16a571b202d82db6badeb96fef9d20ba6489fa5641fee0b857d4be9f05ee0`。
- `tests/mwh_linux_threads_host.py` 为 `81da40e2d41ae014cee7f9f903d6ffb18f1bf4a5f77cb48214d603ff78e3d5a9`。

`x86_64-elf-g++` 16.2.0 初次编译指出参数遮蔽和长度窄化，修复后用项目的
`COMMON_FLAGS`、`X86_FLAGS` 从源码头文件交叉编译三个对象均通过。重放命令如下。

```sh
python3 -B - <<'PY'
import subprocess, sys, tempfile
sys.path.insert(0, 'scripts')
from toolchain import COMMON_FLAGS, X86_FLAGS
compiler = 'x86_64-elf-g++'
headers = subprocess.check_output([compiler, '-print-file-name=include'], text=True).strip()
command = [compiler, *COMMON_FLAGS, *X86_FLAGS, '-fno-builtin', '-nostdinc',
           '-isystem', 'src/user/include', '-isystem', 'src/shared/include',
           '-isystem', 'src/third_party/newlib/x86_64-elf/include', '-isystem', headers, '-c']
with tempfile.TemporaryDirectory() as directory:
    for name in ('launcher', 'broker', 'linux_threads'):
        subprocess.run([*command, 'src/user/mwh/' + name + '.cpp',
                        '-o', directory + '/' + name + '.o'], check=True)
PY
```

本组未单独执行完整原生桥链接或客体。下一步由整合组用当前导出的 SDK 构建
`/bin/mwh`，在受控桌面中启动 Linux 显示探针，核对窗口、交互以及退出后的
授权、会话、窗口和执行域资源。完整 X11 客户端及微信交互仍需分别验证。
