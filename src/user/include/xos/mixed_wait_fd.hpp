// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <poll.h>
#include <xos/mixed_wait.hpp>

namespace xos::mixed_wait {
// glibc native support only: retains the current open description until remove
// or close. Uses POLLIN/POLLOUT plus unconditional POLLERR/POLLHUP/POLLNVAL.
// Return 0 or negative libc errno without modifying errno/TLS. An EAGAIN
// admission did not acquire/register a source and may be explicitly retried.
// Terminal descriptions support POLLIN only; their existing read-only query
// stays with the serialized terminal session across cancellation or timeout.
i64 add_descriptor(context& wait, int descriptor, short events, u64& registration);
}
