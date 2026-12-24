<!-- SPDX-License-Identifier: Apache-2.0 -->
# 网络工具移植依赖审计

2026-11-29。以本地已验证的 `origin/main` 快照 `3f8979d5` 为基线。
本轮对照上游构建文档、XOS 主线实现和历史客体回执。工具上游版本与精确编译开关
在各端口进入构建时再锁定。本轮没有新的工具构建或 QEMU 运行。

## 已确认的共同底座

- **出站 TCP。** glibc `socket.c` 仅接收 IPv4 流式 TCP。P1-H 对独立 profile
  验证了非阻塞 connect、`poll`、`SO_ERROR`、方向关闭和 FD 回收等 43 项；
  零等待路径有明确的新鲜度限制。后续 IPC/Net2 整合也有真实 TCP 子集证据。
  [P1-H 回执](../reports/p1_h_readiness_20261128/README.md) ·
  [主线整合](../history/security.md)
- **名字解析与 DHCP。** 原生 Net2 有经策略授权的 DNS；K4 验证了特定 DHCP/TLS
  安装组合。当前 glibc XOS sysdeps 中未找到把通用 `getaddrinfo` 接到 Net2
  的实现或对应客体回执。先做数字地址或显式地址映射；后续补同 SDK 的 resolver
  接入或为工具适配原生 DNS。 [K4 回执](../reports/p1_k4_installed_dhcp_tls_20261128/README.md)
- **就绪 API。** 当前 `select.c` 只处理单个终端读就绪，不能供 socket 事件循环使用。
  先验证选定工具编译及调用路径确实采用已支持的 `poll` 和 socket 选项。
  [glibc 网络契约](../plans/glibc_net2_socket.md)
- **TLS 与压缩。** 静态 glibc OpenSSL 3.5.9 已验证熵、SHA-256、TLS 1.3 内存通道
  与主机名检查。真实 GHCR 已验证独立的原生 Mbed TLS 路径。要对 curl/Wget 自身的
  TLS 后端再做 socket、SNI、证书链、时钟、CA 搜索路径和关闭行为的客体验收。
  OpenSSL 路径还需部署可读的 PEM CA 输入，或实现并验证预期格式适配。zlib 可用于
  HTTP gzip；zstd 作为可选编解码库，需要重验静态链接及调用。
  [OpenSSL](../work_log/e832a3fc_openssl_static_glibc_foundation.md) ·
  [GHCR 回执](../reports/xypm_ghcr_ci_release_20261129/README.md)

## 工具与切入门

| 工具 | 最小候选和已识别的依赖 | 交付前需要确认 |
|---|---|---|
| curl / libcurl | 静态 glibc，HTTP/1.1；HTTPS 先选 OpenSSL，gzip 可接 zlib。libpsl、IDN、HTTP/2、HTTP/3、SSH 后端和额外压缩先按配置关闭 | 数字 IPv4 HTTP 第一刀。HTTPS 用显式地址映射并保持真实主机名和 SNI，校验 CA。核查 `poll` / `select` 路径及实际 socket 选项；普通域名访问等 resolver 门通过 |
| GNU Wget | TCP、文件 I/O、解析器；HTTPS 可选 OpenSSL 或默认 GnuTLS | 先核 GNU/gnulib configure、HSTS 持久状态和 TLS 选择。复用 curl 阶段取得的同 profile DNS/CA 证据，并做自己的下载回执 |
| nc 类 TCP 客户端 | IPv4 单连接、stdin/stdout、短写、EOF、需要时 `poll` 和 `SHUT_WR` | 先限定出站 TCP，选定上游后扫实现调用；监听与 BSD UDP socket 暂无对应能力 |
| DNS 查询工具 | 原生 Net2 已有受控 DNS；可先做本机原生查询工具验证配置、超时及结果 | 直接移植完整 BIND dig 还需核所选 BIND 的 libuv、liburcu、OpenSSL 与 BSD UDP/socket 事件循环 |
| OpenSSH | 先限定客户端，候选 libcrypto、可选 zlib；需要熵、主机密钥验证、配置和权限文件、会话事件循环 | 先做非交互客户端可行性，随后独立验证终端、认证和信号。sshd 另依赖监听、账户以及特权隔离 |

Net2 原生 UDP 出站与 BSD/glibc UDP socket 分开验。IPv6、监听、ICMP、一般 socket
`select` 及默认发行盘的联网能力均须有单独证据。不得把原生 DNS probe 的结果
登记为 curl 域名可用。

## 下一批验证入口

1. 用同 glibc SDK 做小型目标探针，测数字 TCP、`poll`、非阻塞 connect 与
   `SO_ERROR`，并明确记录使用的 SDK、系统、出站策略和 CA。
2. 锁定 curl 源码和最小功能表，验证 HTTP/1.1 成功下载、截断或拒绝时退出状态；
   加入 HTTPS 显式地址映射、错误主机名与不受信任 CA 拒绝。域名查找另用独立
   对端验 A 记录成功、NXDOMAIN、超时及资源回收，再纳入普通 URL 测试。
3. 首包按同 profile 生成 XPK，将 curl 加入发布工作流和部署目录，再验 `xypm --install curl`、实际下载与内容 SHA-256、
   冷启动回读及卸载，随后进入现有 GHCR 发版门。
   [xypm 发版](../releases/xypm_ghcr_release.md)

上游资料：[curl INSTALL](https://curl.se/docs/install.html) ·
[GNU Wget](https://www.gnu.org/software/wget/manual/wget.html) ·
[BIND 构建依赖](https://bind9.readthedocs.io/en/v9.21.9/chapter10.html) ·
[OpenSSH portable INSTALL](https://github.com/openssh/openssh-portable/blob/master/INSTALL)

## 2026-11-29 · 网络工具移植依赖审计

已核对 glibc/Net2 出站 TCP、DNS、就绪接口、TLS 与静态 XPK 底座。首批候选为
curl HTTP/1.1 和出站 TCP 客户端探针。标准域名解析、实际工具 TLS、BSD UDP 和
监听分别验收。本轮仅审计。
