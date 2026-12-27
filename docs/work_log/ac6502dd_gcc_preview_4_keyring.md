# ac6502dd · GCC 16.2.0 认证输入与 Preview 4 对齐

2026-12-27，#699 后从 glibc 重建桌面工具链。官方 GNU keyring 已更新，
基线 `ad6aca11` 的严格输入检查拒绝了新文件。复用项目在
[Preview 4](https://github.com/Xiao-John/XylophoneOS/releases/tag/xos-sdk-glibc-preview-4)
源码包内已审查的 2026-12-09 版 [认证锁](../../src/ports/gcc/shared_source_auth.json)。
该包 `xos-sdk-glibc-preview-4-sources.tar.zst` 的 SHA-256 为
`0098f7746e143df99033008eb906f0e09ab5353e29e82c7368f30b412add65bd`。

从 GNU 镜像和发行源码包分别取得的 keyring 逐字节相同，共 3,894,664 字节，
SHA-256 为 `4ca09b53f83528ed6b73d2e212f03f659fedc7e16da6369f0ae7b6da5c0acf82`。
[11 月认证记录](9b82d2f0_gcc_shared_source_auth.md)中使用的
`0ed9052a6d6c70bf0cfcbdc59022f94c2493c6df02973f94d19e95ab9f125812`
保留在上版字段。GCC 压缩包、签名及两项签名身份沿用既有锁值。

使用空的专用密钥目录执行 gpgv，原签名验证成功，签名子钥为
`7F74F97C103468EE5D750B583AB00996FC26A641`，主钥为
`13975A70E63C361C73AE69EF6EEB81F8981C74C7`。输出没有过期和撤销状态。
运行 [输入验证测试](../../tests/gcc_shared_source_auth.py) 的 17 项检查均通过，
包括错误身份、重复签名、过期、撤销、异常退出和损坏输入的拒绝。实测以相同锁
完成 glibc 静态 C++ SDK 重建及 profile 绑定校验。
