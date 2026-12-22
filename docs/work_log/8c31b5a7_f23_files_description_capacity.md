# F23 · Files 全局打开描述的独立容量

日期：2026-12-06。基线：`de7ce45bc2f0b91e39f6c290ddf4d7d87a6b6143`。

## 问题与范围

Files 每会话句柄和全局 inode 已有独立配置，但全局打开描述仍固定为 FD×4。
FD256 / Files288 的多个会话可以在共享很少 inode 时先耗尽1024个打开描述。
现有512 inode客体刻意断言description池仍有余量，没有覆盖这一全局额度。

增加 `XOS_FILE_DESCRIPTION_CAPACITY` 和三个构建入口的
`--files-description-capacity`，允许显式32–2048。省略时仍为FD×4：默认1024，
历史FD512档仍为2048。最大值没有超出既有存储上界，FD、句柄和 inode 配置不随它扩大。
Files表沿用原稳定索引、引用、准入顺序与最后关闭/会话退出回收，不增加分配器或服务模型。

系统、native/threading/glibc SDK profile和已有 `file_descriptions_system`
声明同步绑定到实际选择。GNU/PIC重建保留完整策略；使用同一服务的C/native SDK
必须匹配三个Files预算，即会话句柄、全局打开描述、全局inode。FD/VMA仍可独立选择。
历史四宏/五宏头仅在字节与原格式相同且description仍为FD×4时接受；四宏头另要求
Files句柄与FD相同。新独立值不能借旧头获得资格。

没有修改syscall、Files v2 wire、op33观测布局或错误域。默认运行额度不变。

## 定向验证

在已校验的SDK Preview 2工具环境执行，临时产物位于源码外的
`f23-description-checks`，约13 MiB。

```sh
python3 tests/resource_profile_integration_host.py --output "$f23_out/profile"
python3 tests/resource_capacity_audit_test.py
python3 tests/f20_files_resource_observation_host.py \
  --descriptor-capacity 256 --files-handle-capacity 288 \
  --files-description-capacity 1280
python3 tests/f20_files_resource_observation_host.py
```

- **PASS** 既有profile整合runner的81项结果。实际native header staging、GNU/PIC
  规范化、C/C++消费者、旧四/五宏精确字节兼容、配置边界、缺字段、头/清单冲突、
  三个CLI拒绝及跨SDK一致性均通过。FD256与FD512消费者可显式共享description1280。
  该runner原有VMA生命周期及sanitizer检查也通过，没有据此赋予新容量guest资格。
- **PASS** 容量审计14项，包括FD相同但description不同的声明/头摘要拒绝，以及
  系统/native/threading/glibc同时声明1280时一致。审计继续标记运行使用量未观测。
- **PASS** 真实Files+FatFs host，FD256 / Files288 / description1280 / inode256。
  通过多会话实际打开1280个描述，超出原1024上限；填充时用root handles隔离inode
  消耗，随后把一个槽换成真实文件，验证满池仍可转交同一description的别名。
  在peer会话句柄和inode有余量时，失败O_TRUNC与retain_pin均不发新handle、
  不改变文件的`abc`内容、引用或pin。释放一槽后peer能重新打开写描述，证明失败pin
  未留下不可见写排斥；owner退出后alias继续读原inode，最后alias关闭后精确回收。
- **PASS** 默认Files256 / description1024 / inode256执行同一真实服务闭环。
  两次host均同时通过已有27项Files/FatFs语义、清理失败重试、观测授权和wire检查。
- **PASS** `x86_64-elf-g++ (GCC) 16.2.0` 使用仓库 `COMMON_FLAGS`、`X86_FLAGS`
  及正常服务include路径编译生产 `src/user/services/files.cpp`，显式FD256 /
  Files288 / description1280 / inode256。生成profile SHA-256为
  `27003a60eea28ec4618ea3014ddb560c0a2542ea56a6cb034324cfccf70a8341`。
  这是目标对象编译，没有链接或启动系统。

关键实际输出：

```text
PASS Files global description pressure: atomic truncate/pin refusal, alias and peer recovery
PASS Files handle and description exhaustion handles=288 descriptions=1280 objects=256
PASS Files handle and description exhaustion handles=256 descriptions=1024 objects=256
```

## 证据边界

新1280配置的guest、完整GNU重建、SMP及跨服务组合均为 **NOT_RUN**。配置清单仍
标明guest未验；既有Files会话/512 inode guest保留原配置及原资格。本模块的真实
服务host足以验证配置准入和已有生命周期，不新增大型guest或复跑整机矩阵。

| 关键源码 | SHA-256 |
|---|---|
| `src/shared/include/xos/resource_capacity.h` | `b9ae60fa5c7647e0429fcac170752a93d142d0873a9eacb40662d7dd35a60544` |
| `src/shared/include/xos/file_abi.hpp` | `0ac26fe6103780438969b8cc8a1a13491587d5374f07061e1e77f661e0402180` |
| `scripts/resource_capacity_manifest.py` | `9aa947870b73cce056edec4ec84252b3bcd3b6fc03524625e62c293793f8341e` |
| `tests/fixtures/file_semantics/files_resource_observation_host.cpp` | `5ac7d1eaa62ab5989764889185797663ab5a6909b38cd439a7518a752419bfc4` |

## 按序主线整合

将本模块原 PR head `587d72beb5dd3ae914d8a32d2dd616eb407af9b9` 与 #606 后
主线 `a958068e2de71dd65a38a62811b5cae7ebbf50b5` 合并。唯一文本冲突是
`scripts/user_build.py` 的函数参数，保留独立 description 额度、应用卷和 NVMe
配置并集。Files op34/35/36/44、F26 恢复路径及既有 F11/F24–F29 主线内容保留。
无需修改实际 Files 服务或原 host fixture。

容量契约补充：本模块的 Files 配置与 op33 使用量只覆盖 Files v2 的 FAT/匿名
对象池。F26 op36 原生应用卷仍有独立的每会话64个句柄和全局128个打开描述，
不受 `--files-description-capacity` 扩容，也不计入上述 op33 池。

本次只执行以下定向检查，没有复跑原容量矩阵：

```sh
python3 -B tests/f20_files_resource_observation_host.py \
  --descriptor-capacity 256 --files-handle-capacity 288 \
  --files-description-capacity 1280
python3 -B tests/resource_capacity_audit_test.py \
  resource_capacity_audit_test.test_independent_files_descriptions_bind_all_sdks \
  resource_capacity_audit_test.test_files_description_mismatch_with_equal_fd_policy
```

- **PASS** 一次实际 Files/FatFs host：原27项语义与 FD256 / Files288 /
  description1280 / inode256 的满额、失败 O_TRUNC/pin 无副作用、别名及回收路径。
- **PASS** 两项 description 审计：系统与三种 SDK 一致声明1280可通过；FD相同
  但 description 不同仍拒绝。
- **PASS** 三个已合并构建入口的 Python 语法检查。

本次未重构建、未运行 guest；1280配置的运行资格仍限于上述实际服务 host，
不继承 F26 应用卷或旧组合镜像的 guest 资格。原批次证据与源码摘要保留在上文；
本次实际服务关键源码摘要如下。

| 关键源码 | SHA-256 |
|---|---|
| `src/shared/include/xos/file_abi.hpp` | `a22d942cde85c0b255d950f361c30f42dc511bcb3fa262460bd9822938506b76` |
| `src/user/services/files.cpp` | `5954b1b53da9a1445d48c7aa3708dff1ac031f2d114489f3913a5f69a7b09a37` |
| `scripts/user_build.py` | `0c8d6c4545a9a9d8a09accf5625adf5ed94be29cbbecbad6179b00230597b0d8` |
