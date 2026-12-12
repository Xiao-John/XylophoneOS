# d28bab2d · Mobius 会话暂存与局部帧提交

`src/user/interactium/service.{hpp,cpp}` 和 `dispatcher.cpp` 复用协议已有的
每会话一帧上限。`src/user/programs/interactium_service.cpp` 持有静态池，
八个窗口各自保留前台，四个会话各有独立暂存。首个局部写入先保留原行，
整行写入直接初始化，提交只回写本帧已写的行。取消、配置变化、销毁与断连
一起回收绑定。所有权、预乘色逐块验证和实际损伤推导见[契约](../contracts/mobius_multiwindow.md)。
wire 和 SDK 容量不变。

## 实测与复验

基线为 `4c5ff4ee8322214e951fe8116418c07644c8ee80`。本次宿主为 macOS arm64，Apple Clang 21.0.0。
普通系统由 `python3 scripts/build.py` 构建，x86_64-elf GCC 16.2.0、
Binutils 2.47.20260726、NASM 3.02。下述客体结果属于本轮五项优化的整合树
`ae2fa8d57f97c2f9`，ISO SHA-256
`507394445ad0c8a610075d532a5cadb3c6f31ecff10846573531244088a66174`。
本机 QEMU 11.1.2 TCG，单 vCPU。单独分支的镜像、固定 QEMU 11.1.3 与 SMP 需另验。

- `x86_64-elf-size` 对比基线和整合树的 `user_interactiumd.elf`，BSS 从
  32,705,600 降至 25,028,000 字节。静态池少四帧，新增 2,400 字节行标记。
  800×600 单像素提交的前后台复制按循环边界从 960,000 个像素减至 1,600 个，
  此项是操作量，未测帧率。
- `python3 tests/mobius_multiwindow_host.py --output build/ui` 的四组 ASan/UBSan
  通过。修改了 model、control、multiwindow 和 shared_buffer 夹具。多窗 326 次检查
  包括交错会话、同一行多次写、取消、空帧、断连和较小窗口复用。
- `interactium_admission_host.py` 在本机因 Clang 的 `-MM` 列出仓库外的
  `SDKSettings.json` 停止。分别以 `c++ -std=c++20 -Wall -Wextra -Werror -Wshadow
  -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc/shared/include -Isrc/user/include`
  直编测试和 `src/user/interactium/{window_manager,service,dispatcher,service_loop}.cpp`。
  仅 control 多链 `src/user/sdk/launch_control.cpp`。control 18 组、admission 7 组、
  shared_buffer 共享上传回收均通过。首两组加 `-Wconversion` 时旧夹具的符号转换被拒，
  初次将 launch_control 额外链入 admission 也因缺模拟 syscall 失败。完整七项语法组合未验。
- `python3 scripts/build_mobius_multiwindow_probe.py --sdk build/sdk --output build/opt_ui_clients`
  后运行 `python3 tests/mobius_multiwindow_guest.py --system build --fixture build/opt_ui_clients --output build/opt_ui_guest`。
  18 项普通 SDK 客体检查通过，包含双进程图像、焦点、取消、尺寸变化、崩溃与重连。
  本地回执和截图在 `build/opt_ui_guest/`。下一步在独立分支复跑相同命令，线程 SDK 与 Qt 整包另验。
