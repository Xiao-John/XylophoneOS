# 28b5ce49 · F11 静态 Linux 探针

两份不依赖libc的x86-64 Linux ABI程序：write_exit要求write返回完整长度后exit(0)，
unknown_call要求未知号码返回-ENOSYS，再打印标记并退出；失败码分别71/72。
这是用户态捕获/代理未来必须执行的固定输入，不授予XOS运行资格。

构建：`python3 scripts/build_mwh_f11_fixtures.py --output "$MWH_PROBE_OUTPUT"`。
输出目录须不存在。构建器记录工具版本与哈希、源及ELF哈希，核对ELF64/x86-64/
ET_EXEC、无PT_INTERP/PT_DYNAMIC和入口位于可执行LOAD。平铺manifest覆盖所有产物。
本机交叉汇编/链接及ELF结构检查通过（2个程序）；Linux执行与XOS执行均not_run。
预期输出和退出码随报告保存。后续在ECS运行Linux对照，再接入F11真实XOS陷入代理。

## ECS Linux 对照

Ubuntu 22.04.5 LTS、Linux 5.15.0-204-generic、x86-64 的 4 vCPU / 8 GiB ECS
执行同一交叉构建产物，传入前后 ELF 哈希一致。两例退出码均为0，标准输出分别为
`MWH_WRITE_RETURN_OK`、`MWH_ENOSYS_OK`，stderr为空；每例限制5秒。远程临时
执行目录已自动回收。通过只覆盖Linux对照；XOS陷入、代理、坏地址、隔离与撤销仍未运行。
[构建及Linux对照回执](../reports/mwh_f11_linux_reference/linux_reference.json)由云助手
原始输出导出，省略云资源标识，保留程序输出；同目录平铺清单覆盖公开证据。
