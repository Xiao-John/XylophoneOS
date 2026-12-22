# 4c182b7a · F10 官方客户端未登录启动

范围：Linux cgroup采样器及4/8/40 ECS上的官方微信未登录启动对照。
输入沿用 #551 的wechat 4.1.13.29 amd64；用户此前的gnome-wechat安装不可取得。
本轮使用Ubuntu 22.04.5、Xvfb及D-Bus会话；GNOME完整桌面与登录后场景仍待测。

## 采样与限制

`scripts/mwh_linux_sample.py --cgroup "$MWH_CGROUP" --seconds 30 --output "$MWH_SAMPLE"`
仅观察给定cgroup直接成员，最多60秒，每轮间隔200ms（加读取开销）。PID与start_ticks
联合区分进程重用；读/proc前后再核start_ticks。记录每代进程最后一次观察的父进程、
执行文件、线程、FD、RSS与PSS，以及各轮合计的观测最大值和见到的文件映射。
最多256个同轮进程，单进程4096 FD/映射，累计4096身份/路径，超限失败；输出拒绝覆盖。
短命进程、瞬时峰值、嵌套cgroup和完整依赖闭包不在此采样保证内；跨进程读取非原子。
RSS合计重复计算共享页；PSS与cgroup记账口径不同，既有cache可能记在其他cgroup。

## 首次失败与修复

只安装官方包及Xvfb/D-Bus后，第一次启动退出139，动态加载日志报告缺少
`libwayland-client.so.0`和`libEGL.so.1`。补齐两库后第二次仍退出139，报告缺少
`libwayland-egl.so.1`。随后补齐Wayland、XKB/XCB、ALSA/Pulse与GTK运行库，
第三次持续30秒；原始失败原因作为启动调查保留，缺库日志本身不是段错误因果证明。
官方包Depends只列字体，无法凭包依赖声明推断运行闭包。

## 独立空目录复验

使用独立测试账户的全新HOME，无账号输入；会话受MemoryMax=3G、TasksMax=256、
RuntimeMaxSec=45和KillMode=control-group限制，禁用core额度。启动命令：

```sh
dbus-run-session -- xvfb-run -a sh -c \
  '/usr/bin/wechat & child=$!; sleep 5; xwininfo -root -tree; wait "$child"'
```

观察30秒后主动停止整个测试cgroup。窗口树出现292×396的`Weixin`窗口及
`WeChatAppEx`、Chromium clipboard、Qt Selection Owner。这里只证明X11窗口存在，
未做像素、中文输入、登录及消息收发验收。日志保留GPU初始化退出、DRI3不支持及
sandbox多线程警告；未使用`--no-sandbox`或修改客户端二进制。

最终133轮观察的最大合计：15进程、131线程、934 FD、PSS 411961 KiB、
RSS 716952 KiB、cgroup memory.current 146198528字节；包含Xvfb、D-Bus和采样场景
中的shell/sleep等辅助进程，不能直接当作微信单实例额度。各进程值是最后观察值，
不能相加重建某次合计峰值。227个观测映射文件已记录哈希，共847848205字节；
这是观测集合，未登录分支、在线dlopen、插件与其他交互的依赖仍可能增加。

本轮已说明整树128线程规划需要按角色重新测量，不能用此未登录结果冻结最终上限。
下一步：应用角色单独峰值、syscall/flag/ioctl轨迹、GNOME会话和登录后场景；
再据此修订MWH设计的容量profile，推进F12–F14。

## 证据与资源收尾

[最终采样](../reports/mwh_f10_startup/final_sample.json)、
[映射文件哈希](../reports/mwh_f10_startup/mapped_files.json)、
[窗口与服务日志](../reports/mwh_f10_startup/final_journal.txt)、
[来源与未运行项](../reports/mwh_f10_startup/provenance.json)附同目录平铺清单。
远端实际执行的采样器字节与本PR源码哈希一致，导出文件传输哈希核验通过。
前两次失败保留单独文本；第二份仅截取运行日志，省去另已归档的输入清单。

ECS系统盘约用4.3 GiB、余33 GiB，安装目录754 MiB，原包及证据222 MiB，
两份测试HOME合计约14 MiB；测试服务已停止，容器新增0。
本轮复用单个稀疏worktree，交付后回收；其他会话的工作树另由其负责者管理。

验证：实际ECS采样133轮、源码字节匹配、证据manifest及公开路径扫描均通过。
最终用户进程检查为空；磁盘可用35380891648字节。
