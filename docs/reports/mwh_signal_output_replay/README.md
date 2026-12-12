# F13-C7 · 四核短写回放

[归档提交的首次 CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48945126289)
使用头 `b366db72464737f3474060bbb04e01bc4b7a290d`，合并树
`e84f0c1d76ab5d1c94939aeeb8268fa4fd35fb1c` 与该头的 Git 树一致。
系统 build `51e30fb9a8d2c95a`。归档 `16604144426`
的 SHA-256 为 `cb3e1c5e46ed29d104e8299f8272c9f877f7fe1cfb24cb8d65fbc0023e584779`。
校验摘要和 ZIP CRC 后，原样保留[失败报告](ci_failed.json)及[完整串口](ci_failed.serial.txt)。

四核动态套件已记录前三项。pthread 程序真实退出码为 0，第一段写回 256 字节，
第二段写回 36 字节。目标输出在 ROBUS 和 T_OWNER_DEATH_PASS 之间穿插
CPU 2 恢复 owner CPU 1 的第 78 代请求记录，原解析器漏掉完整标记。

在仓库根目录执行

```sh
python3 tests/mwh_dynamic_output_test.py docs/reports/mwh_signal_output_replay/ci_failed.serial.txt
```

[回放结果](replay.txt)检查真实互斥量、条件变量、join 地址和四次 clear_tid 唤醒。
缺字、破损的跟踪记录、没有写入边界、错误长度、多字均必须被拒绝。回放只验证解析器，
保留原次四核套件的失败状态。原[实现资格](../mwh_signal_suspension/README.md)独立归档。
