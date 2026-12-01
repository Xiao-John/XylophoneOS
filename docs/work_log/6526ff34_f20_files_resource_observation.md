# 6526ff34 · F20 Files 服务端观测

在基线 `78c772ad1113496bb3fcb904e8f93dca6a393e74` 上，由生产 Files
对象表提供用量和上限，记录准确的容量拒绝来源、延迟清理及 FatFs 缓存状态。
[专项契约](../contracts/files_resource_observation.md)记录样本口径、受控入口和
现有授权边界。源码占用为 Files 服务、私有观测头及独立测试。无新 ABI，无全局
`state.md` 变更。与其他 F20 模块使用独立工作树，整机基准为 4 vCPU、8 GiB、40 GiB。

## 实测和重现

```sh
PYTHONDONTWRITEBYTECODE=1 python3 tests/f20_files_resource_observation_host.py
PYTHONDONTWRITEBYTECODE=1 python3 tests/f20_files_resource_observation_host.py --descriptor-capacity 512 --sanitize
```

Apple Clang 21.0.0 宿主实跑：默认配置及 FD512 配置各 26 项既有 Files 语义
检查及 5 组观测检查通过。FD512 轮启用 ASan/UBSan。测试编译实际 Files 和 FatFs，
使用私有 16 MiB 内存盘，替换内核 IPC／控制台边界。覆盖真实 FAT 容量和未知空闲值、
共享打开描述、单会话/全局配额与拒绝分类、清理失败后的真实 slot 留存与重试、FAT
空间不足应答、诊断输出边界和饱和计数。交叉 GCC 16.2.0 用 freestanding C++20、
`-Wall -Wextra -Werror -Wconversion -Wshadow -fsyntax-only` 检查常规生产、
隔离探针模式及客体夹具，均通过。宿主首轮稀疏检出缺少已有块后端头，补齐后发现
宿主 Mach-O 不能链接 SDK 选用的弱控制台 hook；诊断最终直接走原有受控 fd 1
写入系统调用，两轮宿主检查复跑通过。

```sh
python3 scripts/build.py --output-dir build/f20_files --files-uncertain-probe
python3 tests/f20_files_resource_observation_guest.py --system build/f20_files --output build/f20_files_guest
```

客体运行器使用普通 SDK 的既有 Files 客户端，在隔离镜像占满一会话的真实句柄、
确认拒绝分类、关闭后确认对象回收，并分别校验系统和探针绑定。该运行器在此记录的
宿主验证阶段尚未实跑。生产授权读取、ECS 和跨服务统一采样仍单独跟踪。
