// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/execution_domain.hpp>
#include <xos/file_client.hpp>
namespace xos::mwh {
inline constexpr const char* root_path="/mwh/rootfs";
struct launch_message { u64 binding,target; };
bool read_exact(file::client& files,u32 handle,u64 offset,void* buffer,u32 length);
bool root_name(const char* input,char* output,u32 capacity);
int broker_main();
int launch(int argc,const char* const* argv);
void diagnostic(const char* message,i64 value);
}
