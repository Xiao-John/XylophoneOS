# YAJL 2.1.0 命令行工具

## 状态

json_verify 检查 JSON 格式，json_reformat 格式化或压缩 JSON。两者均可从标准输入读取，
也可以用 -i 指定一个文件。 [端口描述](port.json) 记录 XPK 摘要及客体验证结果。

## 构建

把 XOS_SOURCE_ARCHIVE 指向[源码锁](source_lock.json) 对应的 yajl_2.1.0.orig.tar.gz，
XOS_SDK 指向匹配[本地 profile](../_local/profile.json) 的 SDK 根目录。在仓库根目录执行以下命令。

~~~sh
export XOS_OUT="$PWD/build/local_ports/yajl"
python3 src/ports/yajl/build.py
~~~

配方编译上游流式解析器和生成器。[文件输入补丁](patches/0001_file_input.patch) 增加 -i 参数，
处理读取及输出错误，并在输入结束时输出尚未收到分隔符的末尾数字。

## 安装与验证

将 XOS_IMAGE 与 XOS_INSTALLED 分别指向已有的 FAT 工作盘和新盘的路径。

~~~sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.yajl-2.1.0.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
~~~

在 xsh 中执行示例，dash 省略 exec-file。

~~~text
exec-file /usr/bin/json_verify -i /usr/share/yajl/notes.json
exec-file /usr/bin/json_reformat -m -i /usr/share/yajl/notes.json
~~~

第一行应输出 JSON is valid 并返回 0。第二行应输出单行对象。

~~~json
{"notes":["C","E","G"],"octave":4,"rest":false}
~~~

[客体用例](guest_cases.py) 还包含多条 JSON 记录、注释、跨缓冲区的对象、末尾没有换行的数字，以及缺失文件和格式错误。

## 已知限制

- 原始归档按 [Debian 源码包描述](https://deb.debian.org/debian/pool/main/y/yajl/yajl_2.1.0-7.dsc) 中的长度和 SHA-256 核对。
- json_verify 默认只接收单条 JSON，-s 接受连续的多条记录，-c 允许注释。json_reformat 默认允许注释。
- 流式格式化可能在输入末尾发现错误前就写出部分内容。调用方应检查退出码。
- 这两个命令只处理 JSON 语法与输出格式。
