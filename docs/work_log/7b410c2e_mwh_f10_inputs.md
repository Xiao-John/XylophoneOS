# 7b410c2e · F10 显式输入清单

范围：`scripts/mwh_inputs.py`、对应宿主测试和本记录。基于已合并的MWH设计。
工具记录显式选择文件的SHA256、长度、相对路径、符号链接目标及ELF解释器。
包名/版本标记为操作者提供；状态为input_inventory_only，依赖闭包未采集、运行未执行。
同一fd读取前后检查inode/大小/时间，最多128文件、累计512 MiB，输出拒绝覆盖。
输入根应使用静止的只读安装快照；本工具不提供抵御并发恶意路径替换的隔离边界。

使用：`python3 scripts/mwh_inputs.py --root "$MWH_ROOT" --file path/to/wechat --package gnome-wechat --package-version "$MWH_VERSION" --output mwh_input_manifest.json`。
`--file`可重复指定主程序、启动器、解释器、库和原包。该清单只覆盖显式输入，
后续须结合实际包管理器、动态依赖和进程树运行采样扩展；不能据此声称闭包完整。
公开前核对所选相对路径和操作者字段；应用数据、环境变量、账号内容不作为默认输入。

验证：`PYTHONDONTWRITEBYTECODE=1 python3 tests/mwh_inputs_test.py` 两组宿主测试通过，
覆盖哈希、内部符号链接、越界路径、重复项、空集、坏ELF和超限稀疏文件。
真实ECS安装版本、完整依赖、CPU/RSS/FD/线程/网络峰值及交互轨迹待取得目标环境后采集。
下一模块：Linux /proc进程树采样与完整ELF依赖枚举，记录PID重用与短命子进程采样缺口。
