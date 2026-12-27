# 从统一 glibc C/C++ SDK 构建 Qt Quick

XOS 静态 Qt Quick 使用两类产物。Linux arm64 的 Qt 6.8.3 宿主工具执行头文件同步、
MOC、RCC、QML 导入扫描、类型注册、缓存生成和 shader 处理。x86-64 XOS 的目标归档、
插件及最终 ELF 由 XOS 交叉工具和选定的 glibc SDK 构建。宿主工具的运行依赖由 Linux
提供。

旧的 Qt Quick 接收方已在 `xos-x86_64-glibc-thread-locks-cxx-v1` 验收。统一
`xos-x86_64-glibc-unified-cxx-v1` 涉及 pthread 和 C++ 配置头、CRT、libc、
libstdc++ 以及 unwinder 的实际字节变化。统一 profile 使用其自身重编的 QtBase、
Qt Declarative 和静态插件。原宿主生成器可从已核验的可搬移套件复用。

`xos-x86_64-glibc-unified-cxx-v2` 已通过重新构建目标前缀、断网接收和
普通 XOS 软件渲染客体验收。使用 v2 的 SDK 和 profile 一同重建，选择 v2
套件内的相同输入链接应用。[v2 构建及客体记录](../../../../docs/work_log/659b4dc2_qt_quick_unified_v2.md)

## 重建目标前缀

准备已通过校验的 Linux arm64 宿主工具套件、锁定 Qt Declarative 原档和统一 SDK 的
`sdk/` 与 `profile.json`。使用 SDK manifest 中的交叉工具及 CMake/Ninja。输出目录
使用 Linux 文件系统以支持 Qt 同步头文件的操作。

```sh
python3 -B src/ports/qt6/quick/build_target.py \
  --host-kit "$HOST_KIT" --declarative "$QT_DECLARATIVE_ARCHIVE" \
  --sdk-build "$UNIFIED_KIT/sdk" --sdk-profile "$UNIFIED_KIT/profile.json" \
  --output "$TARGET_BUILD" --jobs 2
```

在 Linux x86-64 上为 Preview 4 重建 Widgets 时，也可以直接使用同版宿主
QtBase 前缀及锁定的 QtBase 源归档。传入已经核对来源的前缀树 SHA-256。
生成器版本、ELF 机器类型、Qt 源锁、SDK 交叉工具和全部宿主文件会在构建前后核对。

本次使用 Qt 6.8.3 在线仓库 `linux_gcc_64` 的 QtBase 和 ICU 主机归档。
两档 SHA-256 分别为 `d8fe882cae71284a7ca906b70b42840376882fe96f22fce1ba5a7a70ceeec799`
和 `a2543496e1280c6fa348e0791def5026d5bde9e5749d9fc2244866ab0bee8aed`。
将已校验的归档提取到同一新目录后，复制 CMake 导出、工具及其共享库，展开归档内
的符号链接。此步骤生成的前缀树摘要为
`3daca92d7b8c93bab0fe85528a5e5c8cf9e75f62d809d1f1ab566ff4e202290d`。
[Qt 的已发布包索引](https://download.qt.io/online/qtsdkrepository/linux_x64/desktop/qt6_683/qt6_683/Updates.xml)

```sh
mkdir -p "$VENDOR" "$HOST_QT/lib"
bsdtar -xf "$LINUX_QTBASE_7Z" -C "$VENDOR"
bsdtar -xf "$LINUX_ICU_7Z" -C "$VENDOR"
cp -RL "$VENDOR/bin" "$VENDOR/libexec" "$VENDOR/mkspecs" "$HOST_QT/"
cp -RL "$VENDOR/lib/cmake" "$HOST_QT/lib/"
cp -L "$VENDOR"/lib/*.so* "$VENDOR"/libicu*.so* "$HOST_QT/lib/"
```

```sh
python3 -B src/ports/qt6/quick/build_target.py --component widgets \
  --host-qt "$HOST_QT" --host-qt-sha256 "$HOST_QT_TREE_SHA256" --qtbase "$QTBASE_ARCHIVE" \
  --sdk-build "$SDK" --sdk-profile "$PROFILE" --output "$WIDGETS_BUILD" --jobs 4
```

把 `target_receipt.json` 传给 Widgets 套件打包器。Preview 系列的 glibc host
profile 要求这份回执。参数见 [Mobius 构建说明](../../aurora_desktop/README.md)。

构建器检查 SDK/profile、六项交叉工具、源归档、宿主输入和 Qt 配方，安装 QtBase
Core/Gui、Qml/Quick 及必要静态插件。沿用 XOS 软件渲染与原生 Interactium QPA。
目标安装前缀为 `target/`，记录为 `target_receipt.json`。中断后可用相同输入及
`--resume` 继续。QtBase 和 Qt Declarative 只在整个源码提取和补丁链完成后
发布到正式目录。若进程被强制终止，构建目录中遗留的隐藏暂存目录可以在构建停止后
清理。

## macOS arm64 上重建 Widgets

使用区分大小写的工作卷。原生 QtBase 工具与目标前缀分开放置，XOS 仍使用
SDK 指定的 x86-64 交叉工具。下列变量均为绝对路径，`HOST_SOURCE`、
`HOST_BUILD`、`HOST_QT`、`WIDGETS_BUILD`、`WIDGETS_KIT` 和 `APP_BUILD`
各取独立的新目录。使用 GNU patch 和 GNU make。只有 Command Line Tools
的环境可设置 `QT_FORCE_WARN_APPLE_SDK_AND_XCODE_CHECK=ON`，先用
`xcrun clang --version` 和 `xcrun --show-sdk-version` 核对本机编译环境。

```sh
set -eu
qt=src/ports/qt6
echo "56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80  $QTBASE_ARCHIVE" | shasum -a 256 -c -
mkdir -p "$HOST_SOURCE"
tar -C "$HOST_SOURCE" --strip-components 1 -xf "$QTBASE_ARCHIVE"
patch -d "$HOST_SOURCE" --batch --fuzz=0 -p1 -i "$PWD/$qt/patches/0010-xos-host-arm64-acle.patch"
cmake -S "$HOST_SOURCE" -B "$HOST_BUILD" -GNinja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOST_QT" -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DQT_FORCE_WARN_APPLE_SDK_AND_XCODE_CHECK=ON -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON \
  -DBUILD_SHARED_LIBS=OFF -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_BUILD_BENCHMARKS=OFF \
  -DQT_BUILD_TOOLS_BY_DEFAULT=ON -DFEATURE_dbus=OFF -DFEATURE_network=OFF -DFEATURE_sql=OFF \
  -DFEATURE_xml=OFF -DFEATURE_testlib=OFF -DINPUT_opengl=no -DFEATURE_icu=OFF -DFEATURE_printsupport=OFF
cmake --build "$HOST_BUILD" --parallel 4 --target moc rcc uic syncqt cmake_automoc_parser \
  tracegen tracepointgen qvkgen qlalr qtpaths androiddeployqt androidtestrunner macdeployqt qmake
host_sha=$(python3 -B "$qt/quick/stage_macos_widgets_host.py" --qt-build "$HOST_BUILD" --output "$HOST_QT")
python3 -B "$qt/quick/build_target.py" --component widgets \
  --host-qt "$HOST_QT" --host-qt-sha256 "$host_sha" --qtbase "$QTBASE_ARCHIVE" \
  --sdk-build "$SDK" --sdk-profile "$PROFILE" --output "$WIDGETS_BUILD" --jobs 4
python3 -B tests/qt6_widgets_host.py --qtbase "$QTBASE_ARCHIVE" \
  --prepared-source "$WIDGETS_BUILD/qtbase_source"
```

打包工具仅复制 Qt 所导出的 14 个工具和对应的 CMake 包，重定位可执行文件路径。
构建器核对三个主生成器的真实可执行位、Mach-O arm64 头、版本、整个前缀和源归档摘要。
Linux x86-64 独立前缀仍使用 ELF64 检查。构建器绑定同一套交叉工具、SDK 和 profile，
并检查目标归档与安装结果。重放测试独立解压源归档，应用 GUI、glibc 补丁并核对每个文件。

### 从套件链接桌面与独立 Shell

```sh
desktop=src/ports/aurora_desktop/glibc
python3 -B "$desktop/widgets_kit.py" --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --target-receipt "$WIDGETS_BUILD/target_receipt.json" --qt-build "$WIDGETS_BUILD/qtbase_build" \
  --qt-prefix "$WIDGETS_BUILD/target" --qt-source "$WIDGETS_BUILD/qtbase_source" \
  --host-qt "$HOST_QT" --qtbase "$QTBASE_ARCHIVE" --output "$WIDGETS_KIT"
```

带目标回执的 Widgets 套件在制作、接收和重链时，都会核对
`src/ports/qt6/glibc/glibc_toolchain.cmake` 的摘要。glibc 头优先于
`src/user/include` 中的同名原生头，确保 QtCore 枚举目录时读取正确的
`dirent` 布局。更新该工具链后，应从新的目标目录重建 QtBase，再制作套件。

将上一步输出的 `widgets_kit_manifest_sha256` 作为独立输入 `KIT_SHA256`。
`SHELL_PYTHON` 指向装有 PySide6 Essentials 6.8.3 的 Python。
`--build-shell` 将 SVG、壁纸与配置文件复制到输出目录，调用原资源生成器，
逐项核对别名、图标长度和输入摘要。资源文件位于 `$APP_BUILD/shell_assets`。
接收方可同时使用 `--build-mu1-apps` 构建常驻桌面、会话控制器、Notes 和 Qt 示例。

```sh
python3 -B "$desktop/build.py" --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --widgets-kit "$WIDGETS_KIT" --widgets-kit-sha256 "$KIT_SHA256" \
  --build-mu1-apps --build-shell --shell-python "$SHELL_PYTHON" --jobs 4 --output "$APP_BUILD"
```

独立桌面入口为 `$APP_BUILD/mobius_shell.elf`。在新的 FAT32 测试盘上将其导入
`/MOBIUS_DESKTOP.ELF`，通过 `interactium-run /MOBIUS_DESKTOP.ELF` 启动。
常驻桌面与会话控制器继续使用 [MU1 安装和启动流程](../../aurora_desktop/README.md)。

## 在外部目录构建和搬移

将 [软件场景](../../../../tests/fixtures/qt6/quick/)的三个源文件检出到独立应用目录。
客体验收要求应用源目录与仓库逐字节匹配。用 Git 导出可以排除宿主文件系统生成的
元数据。先建立该目标前缀与应用的实际链接回执，再将相同内容组装为可搬移套件。

```sh
mkdir -p "$APP_SOURCE"
git archive HEAD:tests/fixtures/qt6/quick | tar -C "$APP_SOURCE" -xf -

python3 -B src/ports/qt6/quick/build_app.py --source "$APP_SOURCE" --target quick_probe \
  --target-prefix "$TARGET_BUILD/target" --target-receipt "$TARGET_BUILD/target_receipt.json" \
  --host-qt "$HOST_KIT/host_qt" --host-qml "$HOST_KIT/host_qml" \
  --qtbase "$HOST_KIT/qtbase.tar.xz" --sdk-build "$UNIFIED_KIT/sdk" \
  --sdk-profile "$UNIFIED_KIT/profile.json" --output "$REFERENCE_APP"

python3 -B src/ports/qt6/quick/quick_kit.py \
  --target-prefix "$TARGET_BUILD/target" --target-receipt "$TARGET_BUILD/target_receipt.json" \
  --host-qt "$HOST_KIT/host_qt" --host-qml "$HOST_KIT/host_qml" \
  --qtbase "$HOST_KIT/qtbase.tar.xz" --sdk-build "$UNIFIED_KIT/sdk" \
  --sdk-profile "$UNIFIED_KIT/profile.json" --application-receipt "$REFERENCE_APP/receipt.json" \
  --output "$STAGED_KIT"

tar -C "$STAGED_KIT" -cf - . | zstd -o "$KIT_ARCHIVE"
tar -C "$MOVED_KIT" --zstd -xf "$KIT_ARCHIVE"
python3 -B src/ports/qt6/quick/build_app.py --kit "$MOVED_KIT" --source "$APP_SOURCE" \
  --target quick_probe --output "$CONSUMER_APP"
```

搬移后的 Linux 环境提供相同交叉工具和仓库里的 XOS Qt 构建支持。开发者可以仅给
构建器新的套件位置与自己的应用源。构建器从新套件内选择宿主生成器、静态模块、
目标 SDK 和记录，并在链接完成后复核。

## 普通客体验收

```sh
python3 -B tests/qt6_quick_guest.py --image "$SYSTEM/xos-install.iso" \
  --system-manifest "$SYSTEM/manifest.json" --kit "$MOVED_KIT" \
  --app-receipt "$CONSUMER_APP/receipt.json" --payload "$CONSUMER_APP/build/quick_probe.elf" \
  --output "$GUEST_XSH"
```

以当前统一 SDK 构建的 Dash 回执可通过 `--dash-manifest` 在独立盘运行。
验收记录发起启动到首帧的耗时。默认首帧截止时间为 60 秒。在 QEMU TCG 下测量
大型静态程序通过 Dash 启动时，可以显式追加
`--dash-manifest "$DASH_MANIFEST" --first-frame-timeout 240`。
客体验证 QML 动画、文字、来自 QEMU PS/2 的键盘输入、同进程窗口关闭和重新打开，
以及应用、输入线程和图形服务回收。发行载体还须按实际随包的归档、源和对象材料验收
接收者重链接、安装替换和回退。

## 从文件系统加载 QML

使用纳入 `AT_NO_AUTOMOUNT` 兼容修复的 v2 SDK 及其绑定的 Qt Quick 套件。
`quick_file_probe` 用 `QQuickView` 从 FAT 上读取 `Scene.qml`，通过同目录
导入加载 `ScenePalette.qml`。构建阶段只把字体和静态 Qt 模块链接进 ELF。

```sh
mkdir -p "$APP_SOURCE"
git archive HEAD:tests/fixtures/qt6/quick_external | tar -C "$APP_SOURCE" -xf -
python3 -B src/ports/qt6/quick/build_app.py --kit "$MOVED_KIT" --source "$APP_SOURCE" \
  --target quick_file_probe --output "$FILE_APP"
python3 -B tests/qt6_quick_external_guest.py --system "$SYSTEM" \
  --kit "$MOVED_KIT" --app-receipt "$FILE_APP/receipt.json" --output "$FILE_GUEST"
```

两个客体启动使用同一 ELF 和同一 `Scene.qml`，分别部署薄荷和紫色调色板。
验收比较 QMP 像素，对两种调色板各发送 PS/2 按键改变 QML 状态，再关闭窗口，
检查应用、输入线程和图形服务回收及文件读回。
[外部 QML 客体验收](../../../../docs/work_log/0160a0d4_qt_quick_v2_loose_qml.md)
