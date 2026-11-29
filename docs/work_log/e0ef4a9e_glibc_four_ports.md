<!-- SPDX-License-Identifier: Apache-2.0 -->
# jq、Lua、lz4、zstd 的统一 glibc XPK

基线 `e0ef4a9e`。四个端口沿用已锁定的上游归档、包 ID、许可证和现有构建入口。
配方新增 `XOS_GLIBC_PROFILE`，其值为经 SDK 校验的 profile JSON 路径。
该模式的 `XOS_SDK` 指向 glibc SDK 的构建目录，包含 `manifest.json` 和 `sysroot/`。
统一测试 profile 为 `xos-x86_64-glibc-four-ports-v1`，使用 glibc 2.44 静态 SDK、
GCC 16.2.0，启用线程和目录能力。该 profile 独立于 R1 发行盘。

## 复跑

1. 用 `scripts/create_xypm_profile.py create --runtime-family glibc --sdk-build SDK --id xos-x86_64-glibc-four-ports-v1 --feature threads --feature directories --output PROFILE` 生成 profile。
2. 逐包运行 `src/ports/<port>/build.py`，设置 `XOS_SDK`、`XOS_GLIBC_PROFILE`、`XOS_SOURCE_ARCHIVE`、`XOS_OUT`，jq 另设置 `XOS_ONIGURUMA_ARCHIVE`。归档须匹配各端口锁定摘要。
3. 用 `scripts/build.py --output-dir SYSTEM --quiet-demos-on-launch` 构建镜像。用 `src/ports/native_tls/build_probe.py --archive MBEDTLS_ARCHIVE --sdk SDK --output INSTALLER --xypm-profile PROFILE --xypm-installer` 构建同 profile 的客体 xypm。
4. 运行 `tests/glibc_four_ports_guest.py --image SYSTEM/xos-install.iso --profile PROFILE --xypm INSTALLER/xypm.elf --output EVIDENCE jq=JQ_XPK lua=LUA_XPK lz4=LZ4_XPK zstd=ZSTD_XPK`。每个包使用独立 FAT 工作盘。

首轮的 120 秒维护窗口内，Lua 完成安装、执行、冷启动查询和卸载提交，恢复清尾超时。
另外三包的首次安装超时。复跑采用现有发行门的 900 秒维护窗口。

zstd 复跑时首次执行把输出路径误写为位置参数，程序将其解析为第二个输入并退出 1。
改用 `-o` 后，用原 XPK 完整重跑通过。

## 最终结果

QEMU 11.1.2，系统 `6b494fa976ac5b28`。jq 1.8.2、Lua 5.4.9、lz4 1.10.0、zstd 1.5.7
全部通过安装、执行、冷启动回读、卸载和卸载后的再次冷启动。
经离线 FAT 导出核对数据库和文件摘要，两个压缩工具均通过逐字节往返比较。
[验收绑定和客体摘录](../reports/glibc_four_ports_20261129/README.md)。
