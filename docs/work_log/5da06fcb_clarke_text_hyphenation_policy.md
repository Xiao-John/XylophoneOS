# 5da06fcb · ClarkE 文本折行和断字策略

2026-12-13，基线 `6cd4d811`。软件 WebCore 的 `RenderText.cpp` 和
`InlineContentBreaker.cpp` 使用 `canHyphenate` 选择自动断字路径，并在该路径
查询 `lastHyphenLocation`。原图缺失两个外部定义。参照锁定版本的
`SourcesWPE.txt` 和 `PlatformHaiku.cmake`，在 XOS 软件目标中选入上游
`platform/text/Hyphenation.cpp`。这份配置未带断字词典，语言查询返回 false。
自动断字由上游能力分支跳过，分词和折行仍交给 ICU。

## 目标验证

[夹具](../../tests/fixtures/webkit/text_breaks.cpp)在 XOS 页面所有者线程上初始化
WTF，检查英文和中文的自动断字能力，以及真实的 `CachedTextBreakIterator` 行为。

- 带 U+00AD 的英文在索引 5 允许换行。复用同一语言的迭代器后，去掉软连字符的
  单词内部无换行点。
- 两个汉字之间允许换行，前向和反向查找的边界相同。
- 拉丁字母和组合重音构成一个字素，字符迭代跳过组合内部的位置。

使用该提交的 40 补丁准备树和 `--optimize-size` 配置，逐单元构建。
源表补丁仅改变构建选择。[补丁](../../src/ports/webkit/page/text_hyphenation.patch)
通过 GNU patch 零偏移、零 fuzz 正反向核对。用 `link_local_page.compile_flags`
取得真实 WebCore 参数，`xos/cxx` 单独编译上游原件与夹具，`x86_64-elf-nm -gC`
确认两个函数均为已定义的代码符号。使用 `link_local_page.link_command`，
启动段和结尾段同整页链接，组内放入同图的 WTF、bmalloc、ICU 三库、zlib
和静态 SDK 运行库。该局部链接只用于检查文字处理。完整归档、DOM 排版和字体
像素另验。链接器还报告此 SDK 的 sleep、sysconf、madvise、raise 实现警告。

在系统源 `182b02be` 的测试目录对应根运行以下客体检查。

```sh
python3 -B tests/qt6_sdk_probe.py --image "$SYSTEM/xos-install.iso" \
  --payload "$TARGET/text_breaks.elf" --marker XOS_WEBCORE_TEXT_BREAKS_PASS \
  --report "$TARGET/guest.json"
```

程序 41,088,280 字节，所有 PT_LOAD 的内存长度合计 37,169,923 字节。QEMU
11.1.2 客体退出 0，标记出现一次。系统回收 9,215 页，运行前后空闲页 129,328、
任务 3、完成记录 1。测试在默认等待时间内完成。

| 对象 | SHA-256 |
| --- | --- |
| 系统 ISO | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |
| SDK 配置 | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
| 软件配置回执 | `0e67f92aec082b7c49a33c89546e0735a76dfa93f5258b5d29aba1cdd59c989e` |
| Hyphenation.cpp | `0170c1e42766f7d57882843638af3d6ccc8747efd78f514a72da0f7ec6f145ea` |
| 断字对象 | `715e1df093a8c034aebb0ed91f2861316d074889b97863f1f7c1b72ece46c21e` |
| 夹具对象 | `10e032026a0fc54465438c829b235728eb71a1adf19c43c09ab404d87c8f719b` |
| 目标 ELF | `5592ee5b932ec96767471437a2b2dadfcfb1119fd24451fe65b0a3f8aae5cd6e` |
| 客体回执 | `049534ef1c64fc89a9cadc8ffd173edbf051e9f8f15fd09c635b8ae7c0de1952` |
