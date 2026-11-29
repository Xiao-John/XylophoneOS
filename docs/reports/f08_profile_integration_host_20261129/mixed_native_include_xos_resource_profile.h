/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_RESOURCE_PROFILE_H
#define XOS_RESOURCE_PROFILE_H 1
#if defined(XOS_DESCRIPTOR_CAPACITY) && XOS_DESCRIPTOR_CAPACITY != 512
#error "conflicting XOS resource profile"
#endif
#ifndef XOS_DESCRIPTOR_CAPACITY
#define XOS_DESCRIPTOR_CAPACITY 512
#endif
#if defined(XOS_FILE_OBJECT_CAPACITY) && XOS_FILE_OBJECT_CAPACITY != 512
#error "conflicting XOS resource profile"
#endif
#ifndef XOS_FILE_OBJECT_CAPACITY
#define XOS_FILE_OBJECT_CAPACITY 512
#endif
#if defined(XOS_VMA_ANONYMOUS_CAPACITY) && XOS_VMA_ANONYMOUS_CAPACITY != 512
#error "conflicting XOS resource profile"
#endif
#ifndef XOS_VMA_ANONYMOUS_CAPACITY
#define XOS_VMA_ANONYMOUS_CAPACITY 512
#endif
#if defined(XOS_VMA_OTHER_CAPACITY) && XOS_VMA_OTHER_CAPACITY != 1024
#error "conflicting XOS resource profile"
#endif
#ifndef XOS_VMA_OTHER_CAPACITY
#define XOS_VMA_OTHER_CAPACITY 1024
#endif
#endif
