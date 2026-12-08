# MWH F13：Linux 线程消费者

状态：进行中。基线为 main `ecea4775`（#635）。本组接续工作区已有的
Linux clone/futex/robust-list 实现和锁定 pthread 夹具，交付实际 1:1 Linux
线程、TLS、互斥/条件变量、join 与普通 robust owner-death 的限定资格。

## 协作范围

- 主 agent：接续 `src/user/mwh/{broker,launcher,linux_threads}.*`、构建接入、
  契约及本工作记录；独占全部构建和客体运行。
- 线程审查 agent：只读审查 `linux_threads.*` 及已有内核契约，报告具体语义问题。
- 夹具审查 agent：只读审查锁定输入配方、Linux 对照与 guest 测试，报告缺口。

共享 `docs/state.md` 由合并者在里程碑更新。本组过程与结果写在此记录。
源码、测试和配置在绑定构建/客体阶段冻结；所有原有工作区改动按原来源接续。

## 验收与交接

待实际执行后填写：输入与工具身份、源码/SDK/镜像哈希、通过/失败/未运行项及下一步。
本组不增加公共内核 ABI；依赖已实现的 sys128 op11–20。
