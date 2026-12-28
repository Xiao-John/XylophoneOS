# b7c07467 · Mobius 工作盘目录与桌面图标

2026-12-27。基线 `8eb73279`，沿用 [Widgets 构建记录](bd7b5e98_qt_widgets_macos_arm64_mobius_glibc_shell.md)
的 QtBase 6.8.3、glibc 2.44 SDK、macOS arm64 生成器和 x86-64 GCC 16.2.0。
QEMU 11.1.2 TCG，单核、512 MiB，独立 FAT32 工作盘。

## 定位与修复

首次登录创建的 Welcome.txt 经过同步、读回和离线导出，长度均为 54 字节。
原套件的 `QFileInfo` 能查到它，但 `QDir::entryInfoList`、FileStore 和桌面视图
都返回零项。独立诊断程序观察到目录流中 `.`、`..`、Welcome.txt 的名称全空，
类型依次变成 14、15、24。三个数恰好对应 glibc 的 `d_reclen`。

原 CMake 工具链把原生 SDK 的顶层头放到了 glibc 的系统头之前。
Ninja 依赖中有 245 个编译单元读取 `src/user/include/dirent.h`。
原生头在偏移 8 和 9 读取类型和名字，glibc [公开目录布局](../contracts/glibc_files_v1.md)
的对应偏移为 10 和 12。两者结构总长相同，单查 `sizeof` 无法发现问题。

- [Qt glibc 工具链](../../src/ports/qt6/glibc/glibc_toolchain.cmake)把原生用户头搜索改为
  `-idirafter`，保留共享 ABI 和 `xos/*` 的可见性。C 与 C++ 都先使用选定的 glibc 标准头。
- [Widgets 套件](../../src/ports/aurora_desktop/glibc/widgets_kit.py)核对目标回执中
  工具链文件的摘要。旧的预编译 QtCore 会把错误布局带入新应用，须重建目标前缀。
  带目标回执的套件在制作、接收与重链时执行同一检查。旧 profile 的无回执入口沿用原约束。
- [头布局探针](../../tests/qt6_glibc_headers_host.py)读取 CMake 实际生成的编译参数。
  [客体夹具](../../tests/fixtures/qt6/core_smoke.cpp)使用与桌面相同的 QDir 过滤条件，
  在启动文件所在目录找回名称、类型和大小，逐项与独立文件查询对照。

## 对照与重放

使用 `QTBASE_ARCHIVE`、`SDK`、`PROFILE`、`HOST_QT` 和锁定的生成器前缀，
按 [Widgets 目标构建与套件制作](../../src/ports/qt6/quick/unified_sdk.md)
在新目录执行 `build_target.py --component widgets`，并行度 3。
在同一 SDK 的旧、新 QtBase 构建目录上分别运行
[build_core.link_fixture](../../src/ports/qt6/glibc/build_core.py)，两次均使用本次修复后的
应用工具链，唯一区别是所链接的 Qt 库。运行脚本的原始日志目录指向各自的私有输出。

```sh
python3 -B tests/qt6_glibc_headers_host.py
python3 -B tests/qt6_glibc_headers_host.py --sdk-build "$SDK"
python3 -B tests/mobius_widgets_binding_host.py
python3 -B tests/qt6_widgets_host.py
python3 -B tests/qt6_sdk_probe.py --image "$SYSTEM/xos-install.iso" \
  --payload "$OLD/core_smoke.elf" --marker "kind=exited code=5" --code 5 --report "$OLD/guest.json"
python3 -B tests/qt6_sdk_probe.py --image "$SYSTEM/xos-install.iso" \
  --payload "$NEW/core_smoke.elf" --marker QT_GLIBC_DIRECTORY_OK --report "$NEW/guest.json"
```

C 和 C++ 的宿主布局探针及真实 SDK 交叉编译都通过。以修复前工具链重放，
真实 SDK 在类型和名字偏移断言失败。原套件的完整清单和目标回执可复核，
接收方按预期拒绝旧工具链。五组宿主测试通过，包含对回执和清单重新计算摘要后的陈旧套件。

旧 QtCore 客体在目录检查处精确退出 5。重建后的 QtCore 输出
`QT_GLIBC_DIRECTORY_OK` 和 `QT_CORE_SMOKE_OK`，退出 0。
两轮前后资源均为 129367 空闲页、3 任务、1 完成记录。独立的桌面诊断进一步在
新盘首启时读取到 6 个用户子目录、1 个桌面文件、`DT_REG=8` 和正确的 54 字节，
FileSurface 中的 100×100 图标单元可见，屏幕出现图标和标题。此诊断先单独重编
QtCore 的 Unix 文件引擎和目录迭代器以隔离原因。完整桌面交互由整合组另测。

| 输入或输出 | SHA-256 |
| --- | --- |
| 系统 ISO | `4d668ed7ae2ac6f2ff1d43ae2aed6ae9a44b0377cf309afe69bfbc237aef9870` |
| SDK manifest | `9bd27efae657fa4bbc38fff4602f26f82e53f664c09a5363d6084f50efcc64b1` |
| 旧 QtCore | `7d7d1a76050caeeb18ccda4d97a39dc76fb3806e20fcfcc37a1dc7f00dbc0989` |
| 首轮新 QtCore | `853c2e986d58eaf0c42bf8f519b9c07fc54b588de1789064d63f9b61db499838` |
| 旧库夹具 ELF | `dc08f4c21b01a26172e141d883788430736b67d56d4ec49a4b0bce2a7e418ab0` |
| 新库夹具 ELF | `64b9ea3def7b63f62738617f4bad06eecc8fa5c38b341ead0fdba242105e33fc` |
| 旧库客体串口 | `3be013f2a304617aebc757548f61dc2011ec239d7c2a35bc203361662b9c0aed` |
| 新库客体串口 | `b575c3c119f7e2ed0324cea15ec28f70f4750d272f25dc807cfd36f5bacb8706` |

## 完整套件交付

完整目标编译 867/867。Ninja 依赖表中 245 个编译单元均读取选定 sysroot 的
`usr/include/dirent.h` 和 `bits/dirent.h`，读取原生 `src/user/include/dirent.h`
的数量为零。构建期间 Files op45 增加了共享枚举。首轮完成后用相同参数和
`--resume` 重编依赖该头的 `qthread_unix.cpp`、`qeventdispatcher_xos.cpp`
并重新安装 QtCore。再次执行 `ninja -n` 没有待构建项。

使用 [Widgets 制作脚本](../../src/ports/aurora_desktop/glibc/widgets_kit.py)
携带最终目标回执制作可重定位套件。将套件移动到新路径后，以独立清单摘要、
实际 glibc SDK、profile `xos-x86_64-glibc-desktop-cxx-1227` 运行
`verify_kit`，接收校验通过。最终 QtCore 再次链接上述夹具，ELF 和首轮新库的
夹具逐字节一致，QEMU 重跑两个成功标记齐全，资源仍回到 129367/3/1。

| 最终产物 | SHA-256 |
| --- | --- |
| Widgets 套件 manifest | `3297816e09fa0147d3e40be86d7861803d2bfd5c7bb48e4dd326a2185f9a5343` |
| 目标构建回执 | `1fe9643209b7af3b000eb1b798d810cbf4a1e54439f998e3c25bed5443d92a7a` |
| QtCore | `ad082e99c364abed29bb88b37073911850b14ef3d5ceb78d8aa630dfd5904ba0` |
| QtGui | `ba135f2b03fb4bc9b7dff4e6847e9718e8b0937025d21a43ba9095dc1b2c240d` |
| QtWidgets | `0933079cb5d8612c6f97aae06a0d071ee6115bb6616d7e7e3be6069dbdb6fbbf` |
| 最终 QtCore 客体串口 | `bc44a2197ae6b0573aec747c1a81a7d1c35424a6f9dafe0c10ddca968c469338` |

下一步用这份套件重链五个 Mobius 应用，在带 [op45](6e6b7a39_files_rename_noreplace.md)
的整合系统上验证真实桌面文件操作。此轮重建和客体证据适用于 x86-64 glibc Widgets。
Qt Quick 和 AArch64 桌面未在本轮复验。
