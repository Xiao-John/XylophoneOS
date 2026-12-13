# 95ed5c5e · ClarkE same-origin navigation

基线 `182b02be`。ClarkE 导航线负责现有 Qt/liteHTML 浏览器主文档的有界同源
重定向，范围为 `src/ports/aurora_browser/` 的导航策略、内容源、视图和历史，
`tests/browser_http/navigation_policy.cpp`、`tests/aurora_browser_http_guest.py`
和 [浏览器契约](../contracts/aurora_browser.md)。使用既有 HTTP/HTTPS 实现和 Net2
服务。主代理统一管理构建、客体验收和发布。

## 行为与取舍

Qt 的 `content_source` 对 HTTP 和 HTTPS 均调用单次传输，由
`network_policy.hpp` 统一处理 301、302、303、307 和 308。每次相对寻址使用
当前请求作基址，每个新目标须保持原始协议、主机、有效端口。复用
`browser_http::redirect` 的五跳上限，拒绝空目标、同一请求目标、超长地址、
跨源和协议切换。CSS 与 BMP 保留单次请求语义。两种浏览器构建回执记录
`redirect_limit=5`、`same_origin_redirects=true`、`resource_redirect_limit=0`。

每跳均占用同一次导航的三秒绝对期限、17 次请求和 2 MiB 响应预算。传输前预留
容量，完整接收后按报头和正文的实际字节结算，失败的传输保留预留额。中间正文
随下一次请求覆盖，只把最终 2xx 正文交给页面。视图以最终地址解析相对资源和
无标题页面名称。新视图加载成功后才追加历史或更新后退、前进、切换页签、刷新
所选的原条目。候选失败沿用原视图、地址和历史。

## 实测

Apple Clang 21.0.0，C++17。按 `tests/browser_network_policy.py` 的参数把产物放入
独立临时目录，ASan/UBSan 通过。可用以下命令重跑。

```sh
c++ -std=c++17 -Wall -Wextra -Werror -Wconversion -Wshadow -O1 -g \
  -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
  src/ports/browser_http/http.cpp tests/browser_http/navigation_policy.cpp -o "$OUT/probe"
ASAN_OPTIONS=detect_leaks=0 "$OUT/probe"
```

测试使用真实 URL、响应解析和导航循环，按脚本提供各跳响应与时钟。覆盖五类
成功跳转、HTTPS 默认端口、最终相对资源基址、跨源拒绝、资源重定向拒绝、
超长目标、循环、404 和第二跳传输失败，核对拒绝后的地址、耗时、请求数、
响应字节和未退款的失败预留。

另用宿主 Qt 6.12.0、源锁核对的 liteHTML 0.9 头和既有只读片段补丁，
以 `c++ -std=c++17 -arch x86_64 -fsyntax-only` 检查 `main.cpp` 的默认和
`-DXOS_CLARKE_HTTPS` 两种配置。第一轮发现 `view.hpp` 依赖间接引入
`QElapsedTimer`，补上显式头并补齐临时目录内的 SSG 头，两种配置均通过。
仍有既有 QFile 返回值和 liteHTML 枚举警告。宿主 QtCore 临时探针对实际
`content_source` 提供脚本化 HTTPS 回包，验证中间正文丢弃、最终正文及地址、
相对 CSS 基址、资源与跨源跳转拒绝。Python 3.12.15 检查两个构建脚本和客体
脚本语法及回执策略，单独以回环连接核对客体夹具内 HTTP 服务的两跳与资源响应。
上述临时检查均已清理。

## 仍待验收

本轮未执行 XOS 目标 Qt 6.8.3 构建、QEMU、实际 TLS 或远程历史交互。下一步按
[原生 HTTP 客体入口](../contracts/aurora_browser.md#native-http-guest-check)
重建并执行新增场景，核对两跳请求顺序、最终页面与资源摘要、跨端口拒绝、
样式跳转拒绝和资源回收。WebCore 整页、异步导航和 NetworkProcess 各自验收。
