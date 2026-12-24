<!-- SPDX-License-Identifier: Apache-2.0 -->
# Vim 候选许可材料初筛

依据锁定 Vim 9.1.0000 的完整 runtime，对所有文件记录摘要和包含版权/许可关键词的行号。此索引仅用于定位声明，不能判断未命中成员的条款，也不是逐成员法律或分发资格审查。

已确认 Vim 修改版许可证要求在版本输出和启动画面显示修改说明，并按选定方式提供修改材料。候选包含未修改的上游许可证、全部 XOS 补丁、构建配方及修改声明。编辑器运行时还包含 EditorConfig BSD 和 PSF 许可文本；`syntax/asciidoc.vim` 自述 GPL，CMake 的两个脚本引用 CMake 许可；Swift 文件引用 Apache 2.0 和运行库例外；若干拼写目录含 6 个预编译英语词典文件，其说明指向 SCOWL/Hunspell 与 Aspell，部分 diff 和说明提及 LGPL/GPL 来源；`plugin/tarPlugin.vim` 引用 GPL；上游用户手册引用 Open Publication License。对应来源、版本、完整许可与义务需要逐项核查，不能仅凭文件内简短声明推断。

链接器映射列出 35 个从 ncursesw 归档取出的成员，归档成员与构建目录对象逐字节一致；其中 31 个源文件和 4 个生成文件的唯一同名映射均与实际编译日志匹配；生成文件还登记了生成器输入。31 个源文件均含 ncurses 权限声明，版权与声明行号已登记；该映射不等于完整分发义务结论，详见 [成员线索](ncurses_link_members.json)。现已随包保留 ncurses COPYING 与 terminfo 声明。上游 glibc 和工具链相关源码材料由标准候选归档提供，其完整性也需针对 Vim 产物核查。受这些开放项限制，候选不具公开分发资格，发布脚本在登记关闭前拒绝提升。

[runtime 索引](runtime_inventory.json)；可复现的源及构建身份见 Vim 候选回执。

对开头 45 行中带 `License:` 或 `Copying:` 标签的非 Vim 文本作了额外筛选，
结果见 [显式声明线索](explicit_other_notices.json)。例如 `syntax/go.vim`
指向其源码仓库许可证，`syntax/bitbake.vim` 指向外部 COPYING.MIT；原文与
对应完整许可的来源仍需锁定，筛选不能覆盖未使用该标签的文件。

拼写目录内实际有 `en.ascii`、`en.latin1`、`en.utf-8` 各一对 `.spl`/`.sug`
预编译文件；`spell/en/main.aap` 使用五个地区的 `.aff`/`.dic` 输入，但该上游
归档不携带这些原始词典。`README_en.txt` 保留了多个词典来源和版权声明；
尚未证明这六个字节产物的确切输入版本及完整对应材料。

补充检查各文件前 45 行中的特定 GPL 与 Swift runtime exception 措辞，按文件
和摘要登记 [线索](selected_header_license_clues.json)。Swift exception 声明出现在
`ftplugin/swift.vim`、`ftplugin/swiftgyb.vim`、`syntax/swift.vim`、
`syntax/swiftgyb.vim` 和 `syntax/sil.vim`；拼写目录的一些 diff/说明也有
GPL 或 LGPL 措辞。这只是定位，不证明具体来源、版本或发行义务。

新候选包增加仓库已有 GPL v2 和 v3 全文，打包后逐字节核对与仓库副本
一致。此补充不解决拼写词典来源、其他引用许可的完整文本或逐成员义务，
开放项保持未闭合。

链接图中的 SDK 静态成员另已登记 [摘要清单](sdk_link_members.json)：libc 500、
libm 33、libgcc 9、XOS 终端库 10，合计 552 个。归档摘要匹配构建回执绑定的
SDK 清单，归档内无重名成员。XOS 终端库的 10 个成员还结合编译回执、归档
对象字节和 SDK 随附源码摘要映射到各自源文件；其余 542 个成员尚未完成来源
映射。其中 533 个 libc/libm 成员的字节与构建目录中唯一同名对象匹配；
这些对象的调试信息进一步给出 488 个 glibc 源树文件和 6 个生成文件的
编译单元线索；另 39 个没有可识别的调试编译单元，但其依赖文件的首个源文件
与唯一编译日志命令一致，均定位至 glibc 源树。调试信息和单一文件名不覆盖
头文件、生成器或源码完整性，不能当作逐成员许可结论。此清单不构成许可
义务结论。生成程序为 `src/ports/vim/audit_linked_sdk.py`。

六个生成单元中，五个数学包装文件记录了依赖文件里的模板及摘要；`intl/plural.c`
记录了构建日志中的 Bison 命令和 `plural.y` 摘要，生成文件本身含 Bison
骨架的许可及例外声明。尚需核对其他包含文件、生成器材料与实际分发义务。

后续候选新增 SDK 清单绑定的 glibc COPYING.LIB、LICENSES 和 GCC runtime 的
三份 COPYING 材料，内容与该 SDK 的副本逐字节一致。许可开放项继续有效，
这些文本不自动解决对应源码、重链接材料或成员义务的完整性。
