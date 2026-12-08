# MWH F12：动态 Linux 用户态装载纵切

本组基于 F12 operation 7–10 与低窗口页更新修正，提供独立的原生 MWH launcher/broker。
Linux ELF/PT_INTERP 解析、auxv、只读私有 rootfs、Linux FD 与 syscall 翻译均在用户态。
Linux ld-linux/libc 与 MWH 的 XOS SDK 分别构建和锁定，Linux 输入字节保持原样。

输入锁见 `tests/fixtures/mwh/dynamic_inputs.json`，采自授权 Ubuntu 22.04.5 对照实例；
只提交元数据，二进制保存在独立测试输入目录。启动器、代理和 ELF reader 从本会话
既有命令记录恢复后重新提交。本组尚处实验实现阶段，编译已通过，动态客体待复跑。

构建：`python3 scripts/build_mwh.py --system build/mwh --output build/native_mwh`。
客体：`python3 tests/mwh_dynamic_guest.py --system build/mwh --inputs INPUTS --output OUTPUT --cpus 1`。
客体测试绑定系统/SDK、源码、输入和真实结果，保留完整串口并检查资源回收。
当前本机 QEMU 11.1.2，配置要求 11.1.3；固定版本的 F12 CI 独立验证。

待完成：动态程序实际执行与失败修复、VM 区间失败语义审查、ELF/路径负例、四核复跑。
clone/futex、信号、网络和桌面由后续模块推进。本记录不能作为微信运行资格。
