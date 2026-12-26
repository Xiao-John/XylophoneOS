/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_RESOURCE_PROFILE_H
#define XOS_RESOURCE_PROFILE_H 1
#if defined(XOS_VMA_ANONYMOUS_CAPACITY) && XOS_VMA_ANONYMOUS_CAPACITY != 4096
#error "conflicting XOS resource profile"
#endif
#ifndef XOS_VMA_ANONYMOUS_CAPACITY
#define XOS_VMA_ANONYMOUS_CAPACITY 4096
#endif
#if defined(XOS_VMA_OTHER_CAPACITY) && XOS_VMA_OTHER_CAPACITY != 4096
#error "conflicting XOS resource profile"
#endif
#ifndef XOS_VMA_OTHER_CAPACITY
#define XOS_VMA_OTHER_CAPACITY 4096
#endif
#endif
