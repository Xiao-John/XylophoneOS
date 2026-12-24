# unifdef 2.12

## 状态

`thirdparty.unifdef` 提供 `/usr/bin/unifdef`，可根据指定的宏定义筛选 C 源码中的条件分支。包的 SHA-256、验证状态和证据入口见 [port.json](port.json)。

## 构建

`XOS_SOURCE_ARCHIVE` 指向[上游源码归档](https://dotat.at/prog/unifdef/unifdef-2.12.tar.gz)，
SHA-256 及来源见[源码锁](source_lock.json)。将 `XOS_SDK` 指向匹配
[本地 glibc profile](../_local/profile.json) 的 SDK 根目录，然后在仓库根目录运行以下命令。

```sh
export XOS_OUT="$PWD/build/local_ports/unifdef"
python3 src/ports/unifdef/build.py
```

直接编译发布包中的 `unifdef.c` 和 `version.h`。[本地补丁](patches/0001_new_files_only.patch)
将写文件的范围限定为新建输出。包内保留 BSD 两条款的程序与 BSD 三条款的手册授权，见 `COPYING`。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或使用同一 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.unifdef-2.12.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

在 xsh 中运行以下示例，dash 从 `/usr/bin/` 开始输入。

```text
exec-file /usr/bin/unifdef -s /usr/share/unifdef/example.h
exec-file /usr/bin/unifdef -DCOLOR -DLEVEL=2 /usr/share/unifdef/example.h
exec-file /usr/bin/unifdef -x2 -UCOLOR -DLEVEL=3 -o /small.h /usr/share/unifdef/example.h
```

[示例头文件](example.h) 由 COLOR 和 LEVEL 控制。第一条列出这两个宏，退出 0。
第二条输出 `#define SCREEN "color"` 和 `#define LOG_DETAILS 1`，内容有变化时按上游约定退出 1。
第三条在新文件中写入 mono 和日志定义。`-x2` 让成功处理时统一退出 0。
读取不存在的文件、遇到未闭合的条件块或重复写入已有路径时均退出 2。

## 已知限制

- 未指定取值的宏会保留相应条件分支。此程序专门处理条件编译指令。
- 当前 SDK 的 `fchmod` 为桩，无法按上游的临时文件替换流程保留原权限。
  可用标准输出或 `-o` 新建文件。`-m`、`-M` 等原地替换会报 `cannot replace existing file`。
- 上游另附的 `unifdefall` 脚本依赖外部预处理器和 Shell 工具，本包只安装 `unifdef`。
