# BSD Quiz 2.17

## 状态

`thirdparty.bsd-quiz` 安装 `/usr/bin/quiz`，支持把同一组卡片的两列互换来提问。
[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)与其他 BSD 工具共用
[Debian 保存的 BSD Games 2.17 原始归档](https://deb.debian.org/debian/pool/main/b/bsdgames/)。
包内保留完整 `COPYING`、参与构建的源文件的 BSD-3-Clause 声明和更新后的 `quiz.6`。
题库、索引和示范答案为本端口自写，按 Apache-2.0 分发。

将 `XOS_SDK` 指向配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 指向归档目录，
从仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bsdgames_2.17.orig.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/bsd_quiz"
python3 src/ports/bsd_quiz/build.py
pkg="$XOS_OUT/thirdparty.bsd-quiz-2.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[补丁](patches/0001_quiz_decks.patch)使用 `getline` 读取题库和答案，限制题库行长并检查缺失列。
题目列表直接写到标准输出。普通用户安装采用 `NO_SETGID`。新增 `-a` 选项按题库顺序读答案文件，
保留原有的标准输入随机问答和 `-t` 教学模式。

## 安装与验证

`XOS_IMAGE` 指向已停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 输入以下命令。dash 可省去 `exec-file`。

```text
exec-file /usr/bin/quiz
exec-file /usr/bin/quiz -a /usr/share/bsd_quiz/quiz_answers.txt shape sides
exec-file /usr/bin/quiz note sides
```

第一条列出 `shape sides` 和 `note solfege`。第二条从三角形问到六边形，数字或英文都能作答，
示范文件得到 `Rights 4, wrongs 0, score 100%`。两条都返回 0。
第三条跨题组，报告 `invalid categories`，返回 1。
[客体用例](guest_cases.py)也覆盖固定唱名反查音名和答错重试。

## 已知限制

每次答错会提示 `What?` 并多计一次猜测，空行显示答案并计一次错误，读完答案文件会提前结算。
只有随机问答使用 `-t`，需要可读的标准输入。自带题卡是 ASCII 文本，题库用冒号分列，
续行拼接后每条最多 1023 字节。自定义题库使用 `-i` 指向索引，语法见 `quiz.6`。
