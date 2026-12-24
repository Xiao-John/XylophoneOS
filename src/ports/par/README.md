# Par 1.53.0

## 状态

`thirdparty.par` 提供 `/usr/bin/par`，可按指定宽度重新分行、两端对齐并保留邮件引用前缀。包的 SHA-256、验证状态和证据入口见 [port.json](port.json)。

## 构建

`XOS_SOURCE_ARCHIVE` 指向[上游源码归档](https://deb.debian.org/debian/pool/main/p/par/par_1.53.0.orig.tar.gz)，
SHA-256 及来源见[源码锁](source_lock.json)。将 `XOS_SDK` 指向匹配
[本地 glibc profile](../_local/profile.json) 的 SDK 根目录，然后在仓库根目录运行以下命令。

```sh
export XOS_OUT="$PWD/build/local_ports/par"
python3 src/ports/par/build.py
```

按上游 `protoMakefile` 编译五个 C 模块。归档由 [Debian 源码池](https://deb.debian.org/debian/pool/main/p/par/) 提供，
使用 `par.doc` 允许的 MIT 许可，完整文档随包安装。
[本地补丁](patches/0001_file_input.patch) 增加 `-- 文件名` 参数，标准输入和文件共用上游排版逻辑。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或使用同一 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.par-1.53.0.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

在 xsh 中运行以下示例，dash 从 `/usr/bin/` 开始输入。

```text
exec-file /usr/bin/par w24 -- /usr/share/par/note.txt
exec-file /usr/bin/par w16j -- /usr/share/par/note.txt
exec-file /usr/bin/par w0 -- /usr/share/par/note.txt
```

第一条把[样例](note.txt)排成三行，首行为 `The last train crosses`。
第二条将前面三行两端对齐到 16 列，末行自然收尾。前两条退出 0。
第三条把宽度设为 0，输出 `par error:` 并退出 1。更多例子见[验收用例](guest_cases.py)。

## 已知限制

- 支持末尾 `-- 单个输入文件`，省略时从标准输入读取。结果写入标准输出。
- 上游根据字节数决定折行位置，适用于 ASCII 段落。含多字节字符的文本可能出现宽度偏差或从字符中间折断。
