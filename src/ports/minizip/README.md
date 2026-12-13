# MiniZip / MiniUnz

## 状态

[thirdparty.minizip](port.json) 来自 [zlib 1.3.2 的 contrib/minizip](https://github.com/madler/zlib/tree/v1.3.2/contrib/minizip)，
包含 MiniZip 1.1 的两个上游命令。已验证客体安装、双 Shell 打包和解压、卸载及重启复查。

## 构建

从仓库根运行，设置 XOS_SDK 指向与 [profile](../_local/profile.json) 匹配的 glibc SDK。
[源锁](source_lock.json) 记录固定提交、35 个文件的长度与 SHA-256 及确定性 USTAR 摘要。
本地已保存归档。需要从对应版本的 zlib 源树重建时，可执行第一行。

~~~sh
python3 src/ports/minizip/pack_source.py .cache/xos_seed/local_ports --source "$ZLIB_SOURCE"
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/zlib-1.3.2-minizip.tar"
export XOS_OUT="$PWD/build/local_ports/minizip"
python3 src/ports/minizip/build.py
~~~

## 安装与验证

~~~sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.minizip-1.3.2.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
~~~

用法示例，准备好输入文件和可写目录后在 xsh 输入。dash 下省略 exec-file。

~~~text
exec-file /usr/bin/minizip -j /notes.zip /notes.txt
exec-file /usr/bin/miniunz -l /notes.zip
exec-file /usr/bin/miniunz -e /notes.zip -d /out
~~~

## 已知限制

[补丁](patches/0001_file_cli.patch) 使用 glibc 的 stat 和 mkdir，把大文件名缓冲区移出主栈，
对输入、输出和相对路径错误返回非零值。参数选项放在 ZIP 路径前，解压目录放在最后。
面向普通文件，成员名小于 256 字节，未验证时间戳恢复、超大文件或加密归档。
包内含 zlib、MiniZip 和 Info-ZIP 声明。
