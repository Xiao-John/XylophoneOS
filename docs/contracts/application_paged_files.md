# F26 盘上 COW 文件数据与物理页回收

## 范围与兼容

`application_files.*` 的公共服务内部方法、`file_info`、principal、权限、持久
对象 ID、内容代次、rename/replace 和 retained orphan 语义保持。新文件数据移到
独立磁盘区；根快照不再携带文件 payload。服务仍需独占卷、串行调用，主体来自
已认证会话。此变更不新增 Files wire、syscall 或公开 SDK 布局。

新格式为 volume `XOSAPP01` v2 加 catalog `XOSFILE1` v3。已存在的 volume v1
不透明快照仍按原规则读写；其中 catalog v1/v2 则只读解析，允许 list/stat/read
导出，变更返回 `invalid`。没有原地转换或静默重格式化。旧对象 ID 与权限读取
不变；旧 v2 无名 orphan 在导出视图中隐藏而不改写原盘。新格式的 orphan 恢复
继续持久提交回收。旧工具遇到新卷完整、校验正确的 v2 header 必须拒绝，不得
把它当撕裂写而回退到旧根。

## 物理分区和固定 profile

| 区域 | 当前内部格式 |
|---|---|
| 块 0、1 | 原交替 checkpoint；v2 在 offset152 保存 `data_block`，offset160 保存 `data_blocks`，各 u64 小端，纳入块尾 SHA-256。其后保留区必须为零。 |
| 块 2–65 | 64 个 4 KiB metadata 块，足以存两份最大 128 KiB root。追加／回绕只在此区，不能覆盖当前 root。 |
| 块 66 起 | data/index pool。长度为 `min(卷块数-66, 65536)`；后续读取沿用 header 中的已公布几何，拒绝重叠／越界。 |
| 上限 | 当前最多 65536 物理块，共 256 MiB，所有数据和索引共享。小卷按实际剩余容量使用；不使用其后额外空间。未来扩容须另定义 profile/格式规则。 |

只有 format 后的空初始化根可以第一次提交分区格式。已有 v1 payload 不能通过
修改 geometry 冒充 v2。新 files 初始化至少需要块 0–66；实际文件写入还需要
数据页、索引节点与 COW 事务余量。对象数仍为 32；本模块没有用巨大 BSS 或提高
内联数组上限来制造容量。运行对象低于 256 KiB，包含固定 metadata scratch 和
用于旧格式只读导出的 128 KiB buffer；新文件内容始终从数据区按页读取。

## 根、radix 索引与稀疏位置

Catalog v3 的 64 字节头保存文件数量、pool 块数、owner/mode、位图字节数、
radix 层数和 data 起始块。每个文件记录 152 字节：原 112 字节身份、长度、权限、
名字，加 40 字节根引用（u64 块坐标和 32 字节 SHA-256）。随后是精确 pool 位图。
未定义字段为零，整个 catalog 仍受 volume snapshot digest 保护。

每个索引节点 4 KiB，magic `XOSIDX03`，记录 version3、层级、object ID 与
所覆盖的逻辑页前缀。64 字节头后是 64 个 40 字节子引用，其余填零。共九层、
每层六个索引位，覆盖完整 u64 字节地址所需的 52 位页号；顶层多余范围不可
越过文件 EOF。末层引用完整的 4096 字节数据块。空引用要求 block 和摘要均为零。
根和每个父节点的摘要绑定子节点／数据内容；checksum 用于损坏检测，不是 MAC。

读操作逐路径验证所属对象、层级、页前缀、格式和子引用摘要。每次 `read` 从根
重新验证首个请求页的路径。同一次调用内，相邻页共用已校验的索引节点，进入新
子树时重新读取并校验相应层级。每个已分配的数据页都单独读取并核对摘要。
写入部分页时独立验证原路径。未分配的路径返回零，大逻辑 offset 不分配中间空洞。
读取失败时 `actual=0`，调用者不能使用可能已填充的部分输出，必须处理真实错误。
单纯 truncate 扩展只改变逻辑长度。

## COW 预留、发布与回收

写入先拒绝 offset/length 溢出、旧事务和 sequence 耗尽，计算整个范围要分配的
新数据页和不同路径节点数。空间不足在任何 data write 前返回 `no_space`。缩短
文件先预览精确被改路径／末页所需新块；删除整棵树不要求额外 data 容量。

分配始终同时排除当前持久 root 位图和本次候选分配。候选移除的旧块在本事务
仍不可重用。被修改的旧节点先复制；同事务的新节点允许原地完善，因为尚无已
公布 header 引用它。最终候选位图只记录新树可达块；旧根专有页在成功提交后
才可由下一事务复用。重复覆盖无需单调耗尽卷空间。

数据页与索引先写到未被当前根引用的位置；随后调用既有 volume commit：

1. 写候选 catalog root，第一次真实 flush 持久化它和全部新 data/index。
2. 写新 checkpoint，第二次真实 flush 成功后才发布候选内存状态。

整个数据提交仍只有两道 flush。data/index/root 写入或首屏障失败是
`not_committed`，header 写入或末屏障失败是 `outcome_unknown`；失败后必须恢复。
不确定结果不能自动重放。失败候选页仍未被旧 root 引用，恢复扫描不会把它们
误认为占用。磁盘回调在成功和失败返回时都必须结束对 buffer 的全部访问；
DMA/quarantine 继续由既有设备层负责。

truncate 移除 EOF 后节点／数据，并 COW 清零最后一个部分页尾部；以后扩展
不能读回旧数据。unlink/replace 的 retained 目标保持原 ID 和整棵数据树，最后
release 成功提交删除后才释放运行时引用。恢复先验证整个选定 root，再持久
清理失去运行时引用的 orphan；失败不能报已挂载。

## 恢复与损坏边界

Volume 先 flush，再校验两个 header。v2 metadata/data 几何必须受 checksum
保护且合法；两个有效 checkpoint 的几何须一致，唯一转换是初始空 v1 根到
第一次 v2 根。最新有效 header 的损坏数据不允许静默 fallback。

Files 逐树检查所有节点／数据摘要、owner、层级、页前缀、EOF 尾零和物理引用
唯一性，并重新计算可达位图与持久位图逐位比较。共享同一物理页、漏记或多记
块、无主分配、坏 hash、越界路径均返回 `corrupt`；读 I/O 失败返回 `io_error`。
保留字节和位图尾部未使用 bits 必须为零。全部验证完成才暴露文件对象。

该设计要求覆盖写保留旧数据直到新根发布，因此满卷可能没有足够的 COW 余量；
这是真实 `no_space`，不以覆盖旧根换取成功。没有压缩、去重、子目录、多 writer、
无界对象数或共享映射 pin。现有固定 profile 可以存数 MiB 实际内容，但并不
承诺 256 MiB 全部都是用户 payload 或每次大覆盖都能在满卷完成。

## 旧卷导出到新卷

停止旧卷写入并保留备份。新工具可直接只读恢复旧 v1/v2 文件目录，所以不必
让旧写入器接触新 v2 volume。`file-list`/`file-stat` 读取名字、逻辑长度和 mode；
使用 `file-get` 导出数据到新建文件，再在新的镜像执行 create/put/truncate/chmod。
每次导出／导入最多 128 KiB；大逻辑 sparse 文件按实际有内容的区间处理，最后
用 truncate 恢复原逻辑长度，不必把空洞写成实体数据。新卷产生自己的 UUID 与
对象 ID，旧卷对象 ID 不能直接用于新卷。

例如，旧 `alpha` 的数据区间是 offset0 的 4096 字节和 offset4294971390 的
4 字节，逻辑长度为 4294971394；可用以下实际命令迁移：

```sh
python3 scripts/application_volume_image.py file-get "$XOS_OLD_IMAGE" alpha 0 4096 "$XOS_EXPORT_FIRST"
python3 scripts/application_volume_image.py file-get "$XOS_OLD_IMAGE" alpha 4294971390 4 "$XOS_EXPORT_FAR"
python3 scripts/application_volume_image.py format "$XOS_NEW_IMAGE" 4096 102132435465768798a9bacbdcedfe0f
python3 scripts/application_volume_image.py files-init "$XOS_NEW_IMAGE" 0700
python3 scripts/application_volume_image.py file-create "$XOS_NEW_IMAGE" alpha 0600
python3 scripts/application_volume_image.py file-put "$XOS_NEW_IMAGE" alpha 0 "$XOS_EXPORT_FIRST"
python3 scripts/application_volume_image.py file-put "$XOS_NEW_IMAGE" alpha 4294971390 "$XOS_EXPORT_FAR"
python3 scripts/application_volume_image.py file-truncate "$XOS_NEW_IMAGE" alpha 4294971394
python3 scripts/application_volume_image.py file-chmod "$XOS_NEW_IMAGE" alpha 0640
```

输出文件和新镜像必须是未存在路径，避免覆盖旧卷或导出数据。当前没有自动
枚举旧 sparse extent 的 CLI；未知数据区间可以用 `file-get` 分块顺序导出并比较，
迁移时保留旧镜像直至数据与元数据核对完成。旧 v1/v2 catalog 总共至多24个数据页。

## 直接证据

`tests/application_paged_host.py` 执行真实核心：8 MiB pool 中反复提交、恢复并逐
字节比较 3 MiB 数据，另有 1 TiB 跨页 sparse、尾清零、orphan 回收；每次写入均
检查未覆盖受保护的当前 data/snapshot。九个必要持久边界切点覆盖新数据、索引、
root、header 和两次 flush；坏数据／读错误／位图／已封存错误几何均拒绝。
旧权限、引用、替换和 volume 检查继续使用既有 fixtures，旧容量断言已改为真实
pool 预留失败。旧 v1/v2 只读恢复和拒绝变更也已运行。

实际离线常规文件消费者写入／重新打开读回 3 MiB，SHA-256 完全一致，再读回
1 TiB 处跨页数据。客体、硬件掉电、性能资格与 SMP 未由这些结果自动取得；
服务／NVMe 组合客体由单独构建线执行。详见
[工作记录](../work_log/a9bf640e_f26_on_disk_cow_file_data_and_physical_page_recl.md)。
