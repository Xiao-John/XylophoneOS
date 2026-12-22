# FS-08 · 活动目录改名后的多层 dash 继承

外层 dash 先进入 `/dash_cwd`。它调用一个程序将活动目录改名为
`/dash_moved`，并重建旧路径。第二层 dash 由外层进程启动，随后用
`exec` 替换为第三层 dash。第二层和第三层启动的程序都要求
`getcwd()` 指向 `/dash_moved`。只有这些检查全通过，外层才打印
`FILE_IDENTITY_DASH_CWD_OK` 并继续运行完整文件身份探针。

候选为 `cc08f98935fa93fdddf28640bef34faa82ff9bbd`，使用锁定的 XOS SDK Preview 2
构建普通 x86-64 BIOS/ATA 镜像 `5cc6bd9c60515661`，使用此镜像配套
的 SDK 和仓库锁定源码重建 native dash 0.5.13.5。在 QEMU 11.1.3 TCG
中，Xsh、近满 FAT16 和 dash 三次启动共六项检查通过。每次启动后
空闲页、任务和完成记录均恢复到各自基线。

```sh
python3 scripts/build.py --output-dir build/system --quiet-demos-on-launch
python3 scripts/build_dash.py --sdk build/system/sdk --receipt build/dash_receipt.json
dash_elf=$(python3 -c 'import json; print(json.load(open("build/dash_receipt.json"))["elf"])')
XOS_QMP_TRANSPORT=pipe python3 tests/file_identity_guest.py --system build/system \
  --dash-elf "$dash_elf" --report build/fs08_dash/guest.json
```

[客体报告](../reports/fs08_nested_dash_cwd_20261203/guest.json)、
三份串口记录和[构建输入](../reports/fs08_nested_dash_cwd_20261203/inputs.json)
由[证据清单](../reports/fs08_nested_dash_cwd_20261203/manifest.json)校验。
