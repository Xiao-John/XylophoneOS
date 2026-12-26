// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#if defined(__aarch64__)
#include "arch/aarch64/task_backend.hpp"
#elif defined(__x86_64__)
#include "arch/x86_64/task_backend.hpp"
#else
#error "Select a supported task backend"
#endif
