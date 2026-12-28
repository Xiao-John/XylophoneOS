// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#pragma once
#include <xos/abi_types.hpp>

namespace xos::ui {
void init(bool allow_bootstrap = true);
bool available();
// XOSBND1 staged XPKs (DU4): paths under /var/cache/xypm/incoming/
bool boot_bundle_present();
u32 staged_count();
const char* staged_path(u32 index);
bool bundle_marker_present();
bool bundle_marker_write();
bool bundle_install_ok();
void list(const char* path = "/");
void make_directory(const char* path);
void rename_file(const char* old_path, const char* new_path);
void cat(const char* name);
void stat(const char* name);
bool exists(const char* name);
void remove_file(const char* name);
void edit(const char* name);
void filetest();
i64 load(const char* name, u8* buffer, u32 capacity, u32& length);
i64 sync();
}
