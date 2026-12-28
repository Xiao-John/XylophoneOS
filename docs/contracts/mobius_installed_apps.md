<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# Mobius MU3 应用目录 v1

## 声明与构建

安装包可以在 `usr/share/<id>/mobius.json` 放置一个普通 data 文件。它是至多
4096 字节的 UTF-8 JSON，字段恰为下面六项。禁止重复键、浮点数、NUL 和控制字符。
路径使用 xypm 的相对规范拼写，不能带前导斜杠或点组件。

```json
{
  "version": 1,
  "id": "friends.tiles",
  "name": "Tiles",
  "executable": "usr/bin/tiles.elf",
  "argv": ["--board", "4"],
  "icon": "usr/share/friends.tiles/mobius.rgba"
}
```

- ID 等于包 ID，同时满足 MU1 既有字符集与 63 字节上限。桌面本身及内置启动项
  xos.notes、friends.qt_demo、xos.clarke、xos.studio 保留各自既有的准入方式。
- 名称 1–64 UTF-8 字节，首尾无空白。名称仅用于显示。同名时以稳定 ID 区分。
- executable 是本包在 usr/bin 下登记的直接 executable 成员。argv 只列额外参数，
  至多 7 项，每项 1–127 UTF-8 字节。控制器将绝对可执行路径放在 argv[0]。
  不进行引号处理、环境替换或 shell 求值。
- icon 可以为 null，或上述本包 data 成员。格式为 32×32 RGBA8888，逐行紧密排列，
  共 4096 字节。缺失或修改时使用桌面自带图标，禁止把包的路径当作 Qt 资源 URL。

桌面构建者以重复的 `--catalog-package` 选择至多 16 份经同一 SDK profile 验证的
XPK。每个条目固定包 SHA-256、声明和 ELF 的尺寸与 SHA-256、启动参数及图标身份。
同 ID 可以同时准入多次发布。授权只适用于单个精确包，安装声明本身不授予启动权限。
撤回授权时重建桌面和控制器，按对应登录入口的控制器身份成套更新。

## 发现、启动与回收

每次重新打开应用浏览器都重新读取已提交的 xypm v1 数据库和索引。数据库上限 1 MiB，
最多 64 个包、8192 个纳管文件。对照 profile、重复归属、索引绑定和每条记录。
若 transaction、txdata、transaction_commit 存在，或读取前后状态不一致，则整批拒绝，
显示诊断。无声明的已有包继续由原入口管理。未准入的声明只显示已安装状态和包 ID。
已准入应用的声明内容必须符合固定摘要，启动前重新检查登记，再由通用装载器在
同一 Files 只读 pin 上核对 ELF 全文。不一致或缺失时保留错误，下一次打开时可刷新。

桌面通过已认证的 MU1 会话发送稳定 ID。控制器独立选择匹配的声明和参数，按原有期限、
准入、重复请求、子进程上限、状态通知和注销规则工作。应用不获得控制通道。
安装、升级和卸载沿用 xypm 的维护与恢复规则。切换工作盘或在结束会话后维护该盘，
下次打开目录读取新快照。旧控制器按未配置应用返回 not_found。
