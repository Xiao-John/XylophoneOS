/* SPDX-License-Identifier: Apache-2.0 */
#include "../../../ports/lwip/include/lwipopts.h"
/* Match the native service's eight-connection quota for both transports. */
#ifdef XOS_LWIP_DNS_LIFETIME
#define MEMP_NUM_UDP_PCB 12
#else
#define MEMP_NUM_UDP_PCB 8
#endif
#define DNS_RANDOM_TRY(value) xos_lwip_dns_random(value)
#define DNS_MAX_RANDOM_ATTEMPTS 32
/* pbuf/PCB contain native 64-bit pointers on this target. */
#define MEM_ALIGNMENT 8
/* Assertion failures take the normal process fault/cleanup path. */
#undef LWIP_PLATFORM_ASSERT
#define LWIP_PLATFORM_ASSERT(message) do { (void)(message); __builtin_trap(); } while (0)

/* Native dual-stack service; legacy raw diagnostics keep their IPv4 profile. */
#undef LWIP_IPV6
#define LWIP_IPV6 1
#define LWIP_IPV6_AUTOCONFIG 0
#define LWIP_IPV6_SEND_ROUTER_SOLICIT 0
#define LWIP_IPV6_DUP_DETECT_ATTEMPTS 1
#define LWIP_IPV6_NUM_ADDRESSES 3
/* The fragment helper holds an eight-byte pointer on x86_64. */
#define IPV6_FRAG_COPYHEADER 1
