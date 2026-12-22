# d1c1f2c8 · ClarkE 静态 C++ SDK 的展开库计数

2026-12-13，基线 `182b02be`。在为 ClarkE 构建 glibc C/C++ kit 时，
`scripts/build_glibc_static_cxx.py` 已完成 libstdc++ 和展开库的编译与成员核对。
清单阶段读取了只存在于 `compose_unwinder` 局部作用域内的 `original`，抛出
`NameError`，未生成有效 SDK 清单。现由完成替换和摘要校验的函数返回实际保留成员数，
调用者只接收整数。继续在修改归档前关闭原始读取器。沿用现有 SDK 字段、ABI 和运行库。

`python3 -B -W error tests/archive_resource_limits.py glibc_composition_tests -v`
使用 GNU x86_64-elf-gcc 16.2.0 与 GNU ar 2.47.20260726 作为测试中的
`cc` 和 `ar`，通过真实归档替换、恰好保留一个成员及额外改动拒绝。

## 真实构建

```sh
python3 scripts/build_glibc_static_cxx.py --archive "$GCC_ARCHIVE" \
  --signature "$GCC_SIGNATURE" --keyring "$GNU_KEYRING" \
  --sdk-build "$GLIBC_SDK" --output "$KIT/sdk" --jobs 4
python3 scripts/create_xypm_profile.py create --runtime-family glibc \
  --sdk-build "$KIT/sdk" --cxx --feature threads --feature directories \
  --feature stdio_transfer --id xos-x86_64-glibc-clarke-cxx-1213 --output "$KIT/profile.json"
python3 scripts/create_xypm_profile.py verify --runtime-family glibc \
  --sdk-build "$KIT/sdk" --profile "$KIT/profile.json"
```

GCC 16.2.0 上游签名、实际编译、归档复核和配置验证通过。替换展开库的 5 个成员，
其余 142 个成员逐项保留。以该配置构建了页面所有者的目标 ELF。SDK 和配置
两个阶段分别返回 `static_cxx_sdk_built` 和 `candidate_guest_not_run`。

| 对象 | SHA-256 |
| --- | --- |
| SDK 清单 | `fb3abc452ccf54f7ec0c0d4b0a247fde17c2614f1f6634e5b0c73cd9c718f29a` |
| sysroot 树 | `b7085d6ae6f563bf38c5145746030fb4d2463b15f9af13569a5de1abee3c904d` |
| 配置 | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
