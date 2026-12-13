# MuJS 1.3.11

## 状态

mujs 执行 JavaScript，mujs-pp 可精简源码、打印语法树或字节码。附带十二平均律移调脚本。 [端口描述](port.json) 记录 XPK 摘要及客体验证结果。

## 构建

把 XOS_SOURCE_ARCHIVE 指向[源码锁](source_lock.json) 对应的 mujs_1.3.11.orig.tar.gz，
XOS_SDK 指向匹配[本地 profile](../_local/profile.json) 的 SDK 根目录。在仓库根目录执行以下命令。

~~~sh
export XOS_OUT="$PWD/build/local_ports/mujs"
python3 src/ports/mujs/build.py
~~~

两个前端共用上游 one.c 编译的引擎对象。[退出状态补丁](patches/0001_exit_status.patch) 修正
mujs 从重定向标准输入读脚本时的返回值，并让 mujs-pp 在参数缺失或处理文件出错时返回 1。
随包提供 ISC 许可、作者信息以及浮点和 UTF 转换代码附带的声明。

## 安装与验证

将 XOS_IMAGE 与 XOS_INSTALLED 分别指向已有的 FAT 工作盘和新盘的路径。

~~~sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.mujs-1.3.11.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
~~~

在 xsh 中执行示例，dash 省略 exec-file。

~~~text
exec-file /usr/bin/mujs /usr/share/mujs/transpose.js 2 C E G
exec-file /usr/bin/mujs /usr/share/mujs/transpose.js -2 C E G
exec-file /usr/bin/mujs-pp -m /usr/share/mujs/transpose.js
~~~

第一行把 C 大三和弦升两个半音，得到 D F# A。第二行降两个半音，得到 A# D F。第三行显示精简后的源码。
示例用升号表示变化音，音名不合法时返回 2。可用 [guest_cases.py](guest_cases.py) 复验脚本参数、语法树与错误退出。

## 已知限制

- 原始归档按 [Debian 源码包描述](https://deb.debian.org/debian/pool/main/m/mujs/mujs_1.3.11-1.dsc) 中的长度和 SHA-256 核对。
- 以 MuJS 支持的 ECMAScript 语言子集和内置函数为准。宿主系统的模块、浏览器 DOM 和 Node.js API 均不在包内。
- 客体验证覆盖文件模式。交互式行编辑和实时日期取值另需终端与时钟支持。
