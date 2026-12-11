<!-- SPDX-License-Identifier: Apache-2.0 -->
# 0a6bbb5d · Mobius MU1 Preview 4 双入口产品验收

本批延续 [PR #642](https://github.com/Xiao-John/XylophoneOS/pull/642) 的
[常驻控制器预览](f0abd09a_mobius_mu1_runtime_implementation.md)，从 `52f516b6`
开始。目标是在 xsh 和已认证的 Pumpkin 会话运行同一份 XPK 安装盘上的 Mobius、
Notes 与独立 Aurora 示例。

## 构建与准入

目标为 Preview 4 glibc profile `xos-x86_64-glibc-host-6f5426d986aa`。
Widgets 的 Core、Gui、Widgets、静态依赖、生成器及目标回执需要共同绑定到该
profile，再由同一接收构建产生桌面、会话控制器、Notes 与演示应用。三个包分别为
`xos.mobius`、`xos.notes`、`friends.qt_demo`。专用 FAT32 公共卷为 512 MiB；
离线安装后逐一复核包数据库、包内回执和实际 ELF。Pumpkin 的钱包、凭证及私有
存储尾区独立创建。编译、打包和制盘命令见[产品说明](../../src/ports/aurora_desktop/README.md#start-the-mu1-resident-desktop-preview)。

桌面的 Apps 页通过受认证的 list_running 请求获取当前进程，Notes 在此产品入口
使用控制器固定的 --windowed 参数。单独运行编辑器仍可进入原全屏模式。启动请求
在文件映射之后、授予准入前后均核对期限及桌面连接。

## 已完成的局部检查

在 TCG、1 vCPU、512 MiB、普通系统 `9844bd656887db44` 下，对 32 MiB 的原生
ELF 大小探针执行真实 Files pin、SHA-256 核验及装载。原五秒启动期限内未收到
启动成功；启动期限调整到 300 秒后，从已握手到收到成功回执实测为 55.801 秒。
此探针仅用一个带填充的原生 ELF 测量装载耗时。握手、查询及运行快照保持五秒期限。

带窗口启动参数和运行快照客户端的普通/ASan+UBSan 宿主检查各通过模型 202 项、
客户端 42 项。原生 xsh 三应用夹具在同次开机完成 20 轮回收；构建回执测试通过
4 项。正式 Qt 组合的时序和回收由独立产品测试记录。

原生组件回归还覆盖了异常退出。三轮由 Notes 夹具产生真实 faulted 终态，桌面按原请求
读回退出类别，其余两个已存在的窗口在异常之后分别完成新的 configure 往返。
重复注销暴露出桌面销毁通道与内核发布退出记录之间的竞态；修正后控制器在断连时
立即停止接收新请求，最多等待半秒读取真实终态。包含此修正和关闭 stdio 继承的
20 轮原生 xsh 回归通过。


| 原生客体或宿主测试 | 通过范围 | 原始报告 SHA-256 |
|---|---|---|
| 普通/ASan+UBSan 客户端和模型 | 各 42 / 202 项 | `5e974bdf0779b397e1bc9c4a1f0dc8aef53e54d08a2a0c019c07a05f3d5f3e3e` |
| xsh 常规夹具 | 真控制器，每轮恢复 121289 个空闲页、4 个任务、2 个完成记录；停止图形服务后恢复 129411 / 2 / 0 | `68742df8b3488419c1715218493343fb0c9249423201917eb9c2d38d9efe6973` |
| xsh 故障夹具 | 三轮应用故障和其余窗口响应 | `74ca53e5c3cc9c8212996560c0747b31efe4da5c7025178fc72ceb8f9577dccd` |
| Pumpkin 原生夹具 | 构建 `52d2d88ab738297b`。注册、认证后三应用、注销和再次登录、拒绝同大小异内容控制器、管理员撤销和后续拒登 | `9046ec7956be3fb38c7933c525301f5155b909af25385c0e3bb2e00f4976fb29` |
| Pumpkin 普通登录回归 | 构建 `6c052551731ce91c`，原有登录与撤销用例 18/18 | `9f47c052651571f2e572eb3f4aac32046be8e578881d35d73edd45e35ba611fd` |
