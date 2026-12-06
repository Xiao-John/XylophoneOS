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

## 官方客户端输入基线

已在用户提供的4/8/40 Ubuntu 22.04.5 ECS上运行本工具，记录官方wechat
4.1.13.29 amd64包、主ELF、实际解释器和libc共四份输入（累计415530620字节）。
来源及包管理器元数据见[来源记录](../reports/mwh_f10_inputs/source.json)，
哈希、ELF解释器及实际符号链接目标见[输入清单](../reports/mwh_f10_inputs/inputs.json)。
包声明的依赖只有字体，运行期加载和全部库闭包须由后续采样补齐。
此前gnome-wechat安装已不可取得，因此该官方客户端是新建立的可复查基线。
启动调查独立记录，清单工具的runtime_observation字段仍表示该工具未采集运行行为。
