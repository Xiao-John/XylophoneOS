# F26 retained file objects and snapshot space reclamation

基线：PR #568，`8de33a9a5019e371127cac669824d6df03d6bd6f`。本提交完成有界应用卷的打开引用、孤儿回收和磁盘快照复用，不分配公共 ABI。

## 行为

`file_store::retain/release` 由拥有者服务串行调用。移除或原子替换已引用对象时，持久根移除名字但保留对象 ID 和数据，旧引用可继续读写；最后引用成功关闭才持久删除对象。失败不提前释放引用。恢复使旧引用失效，并提交回收全部孤儿；ID 高水位永不回退。XOSFILE1 v2 表达无名对象并读取兼容 v1，旧实现拒绝 v2。

卷根在尾部不足时复用当前根之前的连续空间，两次 flush 和交替 checkpoint 顺序不变。当前根从不被覆盖，任何写入／屏障失败均可恢复旧根或已提交的新根。连续空间不足仍诚实返回 no_space，不伪装压缩器。

## 验证

- `python3 tests/application_volume_host.py --output "$XOS_OUTPUT/volume" --sanitize`：ASan/UBSan 通过，2038 次断言，原持久故障边界以及新增 5 处回绕故障、180 次空间复用。
- `python3 tests/application_files_host.py --output "$XOS_OUTPUT/files" --sanitize`：ASan/UBSan 通过；旧权限、64 位稀疏偏移、原子替换和畸形根覆盖继续通过，新增持有目标替换、重复引用、无名写入、最后关闭、重启孤儿回收和两处关闭失败。
- GCC 14.2.0 宿主生产核心验证；固定交叉工具链／实际客体未运行，环境缺仓库所锁定工具链。

32 个对象／24 个数据页的容量边界未扩大。后续继续接入真实块区域、Files 会话和 SDK；共享映射、子目录、大量实际文件数据与客体资格另行实现。没有修改全局 state 或合并已有 PR。
