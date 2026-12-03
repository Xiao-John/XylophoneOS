# FS-05 · 原生 realpath 的绝对路径

旧实现借助 Files 验证路径存在，随后返回调用者传入的相对路径和点分量。
真实 libc、SDK、Files 和 FatFs 宿主夹具复现了这个问题。修复使用 Files 的
`resolve_path` 按服务持有的 cwd 身份返回绝对路径，再对该绝对路径查询
最终对象。这样保留了末级必须存在、普通文件不能带目录尾斜杠的规则。

`tests/file_identity_host.py` 的 27 项文件语义、27 项文件身份和 12 项
libc 集成通过。新增用例确认活动 cwd 跟随改名、旧路径重建、点分量折叠、
调用方缓冲及分配结果，还覆盖目录、根、缺失分量、普通文件尾斜杠和分离 cwd。

用锁定的 Preview 2 SDK 构建候选 `c196189ecd96d003f423daad7550994bd11b5e4e`，
构建 ID `6c9ee879e5005023`。在 QEMU 11.1.3 TCG 普通 BIOS/ATA
配置中，Xsh、近满 FAT16 与 native dash 0.5.13.5 三次启动共八项检查
通过。Xsh 和 dash 的探针均在 cwd 改名后验证绝对路径、分配结果和错误码。
三次启动的进程资源计数均恢复到各自基线。深路径耗时留待单独采样。

[客体报告](../reports/fs05_native_realpath_20261203/guest.json)、
[输入](../reports/fs05_native_realpath_20261203/inputs.json)和串口记录
由[证据清单](../reports/fs05_native_realpath_20261203/manifest.json)校验。
复跑命令见[文件身份契约](../contracts/file_identity.md#验证与复跑)。
