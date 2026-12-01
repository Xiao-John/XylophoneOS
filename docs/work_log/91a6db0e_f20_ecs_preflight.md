# 91a6db0e · F20 ECS 宿主预算预检

主线基线 `78c772ad`。本模块新增
[预检入口](../../scripts/foundation_ecs_preflight.py) 和
[宿主测试](../../tests/foundation_ecs_preflight_test.py)。直接读取 Linux CPU
affinity、`MemAvailable`、当前 cgroup v2 及可见祖先的 CPU／内存上限、
实际输出文件系统可用块。磁盘输入为预计新增实占峰值，涵盖预计写到该文件系统
的镜像、构建和日志；默认留 8 GiB 磁盘、2 GiB 内存和 1 CPU 给宿主。

在 ECS 宿主直接运行示例，目录应预先存在并位于验收输出的卷。数值是示例请求，
运行前按实际产物峰值修改。

```sh
python3 scripts/foundation_ecs_preflight.py --work-dir work     --guest-cpus 3 --guest-memory-mib 4096 --additional-disk-mib 4096
```

退出码 0 表示当次采样满足请求和保留量，1 表示超预算，2 表示参数或数据源
不可用。报告保留各源原值和分资源判定。工具只读，是执行前检查；实际运行中的
预算、磁盘配额和写入增长仍需由执行环境控制。当前仅支持宿主的标准统一
cgroup v2 挂载。容器可能隐藏外部限制，容器内的读数不能代替宿主预检。
文件系统块统计也不反映额外的项目或容器存储配额。

验证：在 macOS 使用 Python 3 运行 5 项带 Linux 数据源夹具的检查，覆盖
精确边界、父组更紧的 CPU／内存限制、磁盘保留、无上限、部分挂载及畸形输入。
另核对命令帮助、staged whitespace、公共路径检查。没有启动容器或客体。
真实 ECS 上的首次执行和 gnome-wechat 对照采样仍待运行。
