#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check production single-page recovery against a scripted execution domain."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]

fixture = r'''
#include <cassert>
#include <cstring>
#include "page_update.hpp"
using namespace xos;
namespace ed = xos::execution_domain;
using op = ed::operation;
constexpr i64 resources = static_cast<i64>(ed::result::resources);
enum class path { direct = 1, declined = 2, retried = 3 };

static void check(op action, i64 first, path expected, i64 second = 0) {
    ed::request request{};
    request.version = ed::version;
    request.size = sizeof(request);
    request.action = action;
    request.binding = 0x100000003ull;
    request.token = 0x200000005ull;
    request.address = 0x52000000;
    request.value = action == op::page_protect ? 3 : 0;
    const auto original = request;
    int step = 0;
    auto submit = [&](const ed::request& submitted) {
        assert(step == 0 || step == 2);
        assert(!std::memcmp(&submitted, &original, sizeof(original)));
        return ++step == 1 ? first : second;
    };
    auto recover = [&] {
        assert(step == 1 && expected != path::direct);
        ++step;
        return expected == path::retried;
    };
    const auto result = mwh::update_page(request, submit, recover);
    assert(step == static_cast<int>(expected));
    assert(result == (expected == path::retried ? second : first));
    assert(!std::memcmp(&request, &original, sizeof(original)));
}

int main() {
    for (u32 number = 0; number <= static_cast<u32>(op::word_update_wake); ++number) {
        const auto action = static_cast<op>(number);
        if (action != op::page_protect && action != op::page_remove)
            check(action, resources, path::direct);
    }
    check(static_cast<op>(~u32{0}), resources, path::direct);
    constexpr op updates[] = {op::page_protect, op::page_remove};
    for (auto action : updates) {
        check(action, resources, path::declined);
        // Include success, stale, repeating resources and all other ABI errors.
        for (i64 value = static_cast<i64>(ed::result::timeout); value <= 0; ++value) {
            if (value != resources) check(action, value, path::direct);
            check(action, resources, path::retried, value);
        }
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_page_update_') as temporary:
        executable = Path(temporary) / 'probe'
        command = compiler + ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
                              '-I', str(root / 'src/shared/include'), '-I', str(root / 'src/user/mwh')]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        subprocess.run(command + ['-x', 'c++', '-', '-o', str(executable)], input=fixture, text=True,
                       check=True, timeout=60)
        subprocess.run([str(executable)], check=True, timeout=60)
    print('MWH_PAGE_UPDATE_HOST mode=' + ('asan_ubsan' if args.sanitize else 'ordinary') + ' PASS')


if __name__ == '__main__':
    main()
