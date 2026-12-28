# 22e39aba · ClarkE 离线平台与锁定 PSL 数据

2026-12-27，沿用 [a114080b](a114080b_clarke_software_page_build_1227.md)
的软件 WebCore 图、glibc SDK 和主机环境。本阶段的验证范围为独立目标静态库和宿主输入检查。

## 平台边界

`build_platform.py` 按生成的 WebCore 编译选项构建七个 XOS 对象。
`compile_webcore.py` 读取真实依赖文件，为每个对象记录对象摘要、依赖数、依赖内容摘要和编译结果。
平台库逐个复核 x86-64 ELF 成员及顺序，绑定生成图、工具链、源输入与字体。
`page_options.hpp` 在初始化离线主帧前关闭 Cookie 和本地存储，脚本须由调用方显式打开。
平台层返回空 Cookie、拒绝写入、完成删除回调，遇到身份验证挑战时终止请求并通知客户端。
证书编解码仅保存原始证书链与错误位。CPU 图层把重绘区域交给客户，绘制使用调用方的上下文。

`public_suffix.cpp` 在构建目录中使用 QtBase 6.8.3 源包自带的
`libpsl/psl_data.cpp` 和 `libpsl/src/lookup_string_in_fixed_set.c` 原文。
复核压缩包、两份源文件和对应的 MPL-2.0 与 Chromium BSD 声明。
同一 QtBase 包中的 DejaVu Sans 字体与声明也逐项核对。
目标离线字体位于工作盘 `/DEJAVU.TTF`，由 Fontconfig 应用字体集合提供。
PSL 版本固定在该源包的快照。本阶段未接入联网域名或持久化 Cookie 服务。

## 复验

```sh
python3 -B -W error tests/webkit_offline_platform_test.py
python3 -B -W error tests/webkit_public_suffix_host.py --qtbase-archive "$QTBASE_ARCHIVE"
python3 -B src/ports/webkit/page/build_platform.py \
  --sdk-kit "$XOS_SDK_KIT" --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" \
  --qtbase-archive "$QTBASE_ARCHIVE" --output "$PLATFORM_OUT"
```

宿主平台三项通过，包括重排或缺失成员、图和配方漂移、字体替换、归档重复成员与链接项。
PSL 29 例在普通构建及 ASan/UBSan 下各通过一次，覆盖精确规则、通配规则、例外、
私有域、IDN、未知后缀与异常标签。七个目标单元在首轮编译中均通过，GNU ar
生成的 `libclarke_offline.a` SHA-256 为
`309fd7906b626762514969b6cd6442c961ad2df0bdab06998ff9a63ad46ffaa5`。
随后校验器补充了链接脚本身份、退出值和依赖计数类型检查。
整页链接将使用更新后的配方重新构建和核验平台库。
