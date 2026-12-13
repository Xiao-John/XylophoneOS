# 静态 glibc SDK 的链接诊断

使用[随包 profile](../../../src/ports/_local/profile.json) 绑定的 glibc 2.44 SDK 与 x86_64-elf GCC 16.2.0。
以下记录来自头文件和实际链接。客体安装与双 Shell 检查见[应用验收记录](README.md)。

## 普通用户安装与组标识

上游 BSD Games 2.17 的多个命令在入口处调用 setregid(getgid(), getgid())。
对[数字工具](../../../src/ports/bsd_numbers/README.md)、[文字游戏](../../../src/ports/bsd_games/README.md)和
[月相及轮转](../../../src/ports/bsd_puzzles/README.md)，普通用户构建通过 NO_SETGID 省去该步骤。

在仓库根目录设置 XOS_SDK，使用与端口相同的链接脚本、启动对象与静态库复现。

~~~sh
PYTHONPATH=scripts python3 - <<'PYTHON'
import os, shutil, subprocess, tempfile
from pathlib import Path
from port_glibc import GlibcPort

with tempfile.TemporaryDirectory() as work:
    out = Path(work)
    cc = shutil.which("x86_64-elf-gcc")
    sdk = GlibcPort(Path(os.environ["XOS_SDK"]), Path("src/ports/_local/profile.json"), out, cc)
    source = out / "group.c"
    source.write_text("#include <unistd.h>\nint main(void) { return setregid(getgid(), getgid()); }\n")
    subprocess.run([cc, *sdk.start, "-std=gnu11", "-O2", "-mno-red-zone", "-fno-pie", "-fno-pic",
                    "-fno-stack-protector", source, *sdk.end, "-o", out / "group.elf"], check=True)
    sdk.check()
PYTHON
~~~

链接完成。警告去重后按名字排列如下。

~~~text
getgid is not implemented and will always fail
raise is not implemented and will always fail
setregid is not implemented and will always fail
~~~

## 标头与库的对应关系

sysroot/usr/include/gnu/stubs.h 的 SHA-256 为
2d0992efbb396afcaa71ba7a76207d31db0bc966515d1b23f98c3a977b9a6139。
该文件的 62、143、186 和 247 行分别标记 getgid、raise、setregid 和 umask。

- 上述最小程序的 raise 警告来自 libc.a 中的 abort.o。测试没有调用 abort 或验证信号行为。
- [sbase_armor](../../../src/ports/sbase_armor/README.md) 链接时报告
  mode.c 的 getumask 引用 umask 桩。解码器用同一编译单元的 parsemode 读取头部，
  输出文件沿用工作盘创建时的权限。模板中的权限字段只供识别。
