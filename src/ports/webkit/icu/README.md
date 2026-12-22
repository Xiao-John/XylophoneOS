# ClarkE 的 ICU4C 静态依赖

使用 ICU4C 79.1 的 `data`、`i18n` 和 `uc` 组件。构建器先用 Unicode 官方仓库
固定版本的公钥表核对归档签名，再分开构建 Linux 宿主数据工具和 XOS 静态归档。
ICU 在构建系统中识别 `x86_64-unknown-xos`，目标关闭共享库、插件动态装入和文件
`mmap`。Unicode 数据打入目标静态归档。[源码锁](source_lock.json)

需要宿主 C/C++ 编译器、GNU make 4、Bash、Python 3.12 或更新版本和 `gpgv`。
使用与 glibc C/C++ SDK 上游构建回执匹配的交叉编译器与 binutils。取得源码归档、
对应 `.asc` 和固定 Git 提交下的原始 `KEYS` 文件后运行。

```sh
python3 src/ports/webkit/icu/build_target.py \
  --archive "$ICU_ARCHIVE" --signature "$ICU_ASC" --keys "$ICU_KEYS" \
  --sdk-build "$GLIBC_BUILD" --sdk-profile "$GLIBC_CXX_PROFILE" \
  --output "$ICU_BUILD_DIR" --jobs 4
```

原生构建阶段用宿主编译器生成数据工具。目标阶段单独设置 `COMPILER_PATH`
及 `PATH`，优先选用与 SDK 匹配的 ELF 汇编器和链接器。原生 `pkgdata`
输出 GNU 汇编，再交给目标 GCC 生成静态数据归档，支持跨宿主对象格式构建。

`install` 子目录提供头文件和目标库。根目录 `manifest.json` 绑定源码、SDK 树、
配置文件、构建配方、交叉工具和三个静态归档。WebKit 配置时，将该安装目录和
目标 sysroot 放入目标查找根，继续保持宿主库隔离。

## 同一 SDK 下复用 ICU

将 `--icu-target "$ICU_BUILD_DIR"` 传给[字体构建器](../fonts/README.md)。
输入为含 `manifest.json` 与 `install/` 的构建根。接收方直接引用安装前缀，
只需要这两项构建输出。历史固定归档仍通过 `--icu-archive` 传入。

[输入核对](icu_target.py)的两个入口接收 `Path` 参数。调用方在构建前保存
`receipt = load_icu_target(target, sdk_build, sdk_profile)`，写出自己回执前调用
`verify_icu_target(target, sdk_build, sdk_profile, receipt)`。返回的字典可直接
保存到消费方回执，包含第一次读取的 `manifest_sha256`。两次都要校验完整
SDK 和 profile、六件交叉工具、锁与配方，并从固定路径重新读取三个静态库和
整个 `install/include` 目录。每个库的成员须为 x86-64 ELF 可重定位对象。

`source_lock.json` 的公共头摘要独立取自已核对的 ICU 源码归档。上游
`common`、`i18n`、`io` 的安装规则分别复制 103、100、2 个头。更新 ICU 时，
按下列方式从仓库根目录重算当前配置的头文件数量与摘要。

```sh
python3 -B - "$ICU_ARCHIVE" <<'PY'
from hashlib import file_digest, sha256
from pathlib import Path
import re, sys, tarfile
sys.path.insert(0, 'scripts')
from xypm_format import canonical, load_json, sha_file
archive = Path(sys.argv[1])
lock = load_json('src/ports/webkit/icu/source_lock.json')
assert sha_file(archive) == lock['archive_sha256']
headers = {}
with tarfile.open(archive, 'r|gz') as source:
    for member in source:
        match = re.fullmatch(r'icu/source/(?:common|i18n|io)/(unicode/[^/]+\.h)', member.name)
        if match:
            assert member.isfile() and match[1] not in headers
            headers[match[1]] = file_digest(source.extractfile(member), 'sha256').hexdigest()
print(len(headers), sha256(canonical(headers)).hexdigest())
PY
```

## 客体验收

客体夹具 [icu_smoke.c](../../../../tests/fixtures/webkit/icu_smoke.c) 通过三个目标归档
静态链接，验证 NFC 标准化、德语大小写、英文词边界和排序。合格标记为
`ICU_SMOKE_OK`，需要同时核对真实进程退出及资源恢复。JSC 解释器和 WebCore 的
运行各自验收。

```sh
export XOS_ICU_SDK="$GLIBC_BUILD/sysroot"
export XOS_ICU_CXX_INCLUDES="$ICU_BUILD_DIR/drivers/cxx-includes.txt"
export XOS_ICU_CC="$(command -v x86_64-elf-gcc)"
export XOS_ICU_CXX="$(command -v x86_64-elf-g++)"
export COMPILER_PATH="$ICU_BUILD_DIR/drivers/binutils"
"$ICU_BUILD_DIR/drivers/cc" -c -I "$ICU_BUILD_DIR/install/include" \
  tests/fixtures/webkit/icu_smoke.c -o "$ICU_BUILD_DIR/icu-smoke.o"
"$ICU_BUILD_DIR/drivers/cxx" "$ICU_BUILD_DIR/icu-smoke.o" -Wl,--start-group \
  -L"$ICU_BUILD_DIR/install/lib" -licui18n -licuuc -licudata -Wl,--end-group \
  -o "$ICU_BUILD_DIR/icu-smoke.elf"
python3 tests/qt6_sdk_probe.py --image "$XOS_INSTALL_ISO" \
  --payload "$ICU_BUILD_DIR/icu-smoke.elf" --report "$ICU_BUILD_DIR/guest.json" \
  --marker ICU_SMOKE_OK
```
