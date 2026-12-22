// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "file_pager_fixture.hpp"

namespace multi_pager_fixture {
using namespace pager_fixture;

struct region {
    const char* service;
    u64 begin;
    u8 seed;
};

constexpr region first{"f22_multi_left", address, 0x53};
constexpr region second{"f22_multi_right", address + mapping_bytes, 0xd7};
}
