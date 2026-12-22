# 2e3f89a6 MITNC 1.0 许可证迁移

用户已决定立即迁移，并确认已与开发者商议一致。本次以主线
`22301a2676c9bc7e30abc271a975bcd82928a157` 为输入，保持单一工作树。
范围覆盖项目当前可独立授权的自有代码、贡献政策、检查工具、系统和 SDK
分发材料，以及八个既有 PR 的独立许可证对齐。历史发行与冻结证据保留原件，
localpilot 是独立项目。

七名子代理均使用 `gpt-6.1-terra`、`medium`，按平台并发配额分批执行。
主代理负责共享政策、交叉复核、Git、统一构建和交付。独占范围如下。

| 任务 | 独占范围 |
|---|---|
| 政策与文本 | LICENSE、NOTICE、README、Discipline、C10、licensing 与迁移说明、历史 Apache 文本 |
| 第三方边界 | 例外清单、组件登记、兼容说明与 glibc 编译输入闭包 |
| 核心声明 | boot、kernel、shared、user 的许可头 |
| 检查工具 | license_policy、license_audit 与对应宿主回归 |
| 工具与测试声明 | scripts、tests、experiments 的许可头及生成模板 |
| 端口声明 | src/ports 独立自有代码与当前说明 |
| 分发复核 | glibc kit、CPython、系统示例、Qt 重链接材料与包的许可随行 |

MITNC 原文固定到 the-shop/mitnc 的
`c60939f0d38bcd3368c16680de33d2cf96adb87a`。根 LICENSE 仅调整版权行。
历史 MIT、Apache 已授权限继续适用于相应原作品，包括适用的 Apache 专利授权。
当前默认标识为 `LicenseRef-MITNC-1.0`，项目采用 source-available 表述。
正式文本及生效边界见 [迁移说明](../license_migration.md)。

机器例外使用精确文件或目录边界前缀，保留第三方补丁和运行库组合所需的兼容
授权。初轮复核进一步发现 glibc 的静态、共享支持构建会使用部分 XOS SDK、
装载器及内联头，已按实际编译单元与可解析的递归本地 include 闭包逐项登记。
该登记说明构建输入，不能据此推定每个对象都进入最终链接段。
生成 resource_profile.h 的模板也保留相同兼容授权。
[详细边界及路径](../license_compatibility.md)由例外清单统一供检查工具使用。

历史 MIT 清单保留原 base_commit 与 files，补充该提交下全部 164 个文件的字节
摘要，支持无 Git 导出的源码审计。历史文件与基线相同可沿原声明，发生自有
修改时要求相应混合标识。源码审计覆盖活动源码目录；冻结报告中的历史脚本
维持其提交绑定。新增检查拒绝过宽或重叠例外、非规范路径、缺失材料和伪造头部。
SDK 审计另核对全部当前构建来源，旧产物不能借新的文件头获得新资格。

新系统 SDK 继续使用统一材料复制入口。独立 glibc kit、CPython 包、系统示例、
glibc 对应源码及 Qt Quick 重链接材料和包补齐当前许可证、NOTICE、历史 MIT
文本及基线、历史 Apache 文本与例外登记。新材料由实际包清单或 kit 树摘要绑定。
WebKit 三个自有平台源和 OpenSSL 自有配置的锁定摘要随许可头更新，第三方
归档与上游补丁字节保持原值。

机械复核已对 2036 个既有源码文件逐一剥离许可声明与历史许可说明后比较，
内容一致。材料和检查工具的功能变化另行审查和定向验证。
最终构建、SDK/包实物、客体及各分支结果由本次平铺证据清单绑定。

八个分支按各自原始输入叠加迁移，保留依赖关系和原有功能边界。
相关 PR 为 #642、#657、#684、#692、#693、#694、#695、#696。
各分支新增自有源同样按实际来源分类，冻结报告继续绑定迁移前实测。
本次不将不同 PR 的功能合并到许可证迁移分支。

终端支持 SDK 的输入清单新增 NOTICE、Apache 历史文本、MIT 历史基线与例外。
应用打包入口对带 MITNC 声明的新终端 SDK 要求全部配套材料，旧 Apache SDK
继续使用其原有完整声明。宿主回归覆盖逐项缺失拒绝与两代 SDK 的声明随行。
GNU Make 构建配方、两个 GCC/Binutils 配置输入与生成 driver specs 按精确范围
保留兼容声明。源码与头文件的例外、构建配方、生成材料分别登记。

## 最终实测

代码执行提交为 `aaf700bfda6e78da2897bf52701b0c74c426f571`，新系统为
`173cb2d4daf8795f`。按该 Git 提交核对 2822 项来源和 355 项产物。系统
SDK 的 14 项许可材料、当前输入快照和注册组件核验通过。原生终端客体
10 项通过，包含重启与 8 轮容量回收。

11 套宿主回归共 124 项，123 项通过，macOS 跳过 1 项 Linux 地址空间检查。
glibc kit 从已核验历史 SDK 重新组装当前许可材料，构建并打包新示例，客体
5 项通过。历史运行库和安装器按原摘要复用，未冒充完整 glibc 重建。
终端支持库独立重编译 20 个单元，193 项输入及 194 项输出匹配，六份许可
材料与源文件逐字相同；该新支持库尚未完整 SDK 重链接和客体验收。

两个额外的平台相关宿主检查未通过，原因为 macOS 缺 Linux renameat2，以及
Apple 主机编译器不接受该 x86-64 VM 测试目标。初次示例客体在音频服务仍占用
时拒绝维护，停止音频后用新盘复验通过。初次终端支持库构建拒绝没有资源配置
的历史头集合，显式生成当前配置并换新输出后通过。这些初次失败与限制均保留。

最终范围与去除宿主路径后的报告见 [验证目录](../reports/mitnc_1_0_migration/README.md)。
八个 PR 的迁移提交已推送并核对远端，MWH 子分支接入父分支的迁移提交后，
文件树保持完全一致。各 PR 正文已补迁移与历史证据边界，完整第三方包和各线
功能矩阵沿既有专项继续，历史发行资产未重新发布。

主要执行命令如下。

```sh
python3 -B scripts/license_audit.py --repository-only
python3 -B tests/license_policy_host.py
python3 -B tests/mitnc_materials_host.py
python3 -B tests/release_inputs_host.py
python3 -B tests/release_sdk_binding.py
python3 -B scripts/build.py --output-dir build/mitnc_migration/system_release
python3 -B scripts/license_audit.py --build build/mitnc_migration/system_release
python3 -B tests/w1_wait_smoke.py --probe tty_exec \
  --system build/mitnc_migration/system_release --output build/mitnc_migration/native_release_guest
python3 -B scripts/package_glibc_sdk.py --sdk-build build/xypm_https_sdk_full \
  --profile build/glibc_four_ports/profile.json --output build/mitnc_migration/glibc_kit_release
python3 -B scripts/build_glibc_terminal_support.py \
  --sdk build/mitnc_migration/terminal_sysroot --output build/mitnc_migration/terminal_support_retry
```

工具为 Python 3.12.15、Apple Clang 21.0.0、x86_64-elf-gcc 16.2.0 和 QEMU 11.1.2。
下一步由维护者审阅统一迁移 PR #697。功能 PR 继续按各自依赖顺序审阅，
许可证迁移分支没有合并这些功能。

许可 CI 显式检出各 PR 的 head 提交，核验该分支迁移快照。初轮对 GitHub
合并树执行时，三个早期分支会读到主线后加但尚未随主线迁移的 Apache 文件，
因此失败。明确 head 后仍检查该提交全部活动源，客体和其他整合任务继续验证
GitHub 合并树。主线应先审阅统一迁移 #697，各功能 PR 保持各自来源记录。
