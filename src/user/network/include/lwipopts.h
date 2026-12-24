/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#include "../../../ports/lwip/include/lwipopts.h"
/* Match 24 application connections, with private DNS/DHCP capacity. */
#ifdef XOS_LWIP_DNS_LIFETIME
#define MEMP_NUM_UDP_PCB 29
#else
#define MEMP_NUM_UDP_PCB 24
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

/* Bounded pools for the native twelve-session profile. Raw stays unchanged. */
#undef MEM_SIZE
#define MEM_SIZE (192 * 1024)
#undef MEMP_NUM_PBUF
#define MEMP_NUM_PBUF 96
#undef PBUF_POOL_SIZE
#define PBUF_POOL_SIZE 96
#undef MEMP_NUM_ARP_QUEUE
#define MEMP_NUM_ARP_QUEUE 24
/* Keep concurrent applications' accepted packets until one neighbor resolves. */
#define ARP_QUEUEING 1
#define ARP_QUEUE_LEN 24
#undef MEMP_NUM_TCP_PCB
#define MEMP_NUM_TCP_PCB 32
#undef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG 128
#define MEMP_NUM_ND6_QUEUE 32

/* Static link recovery runs the same upstream IPv4 conflict detector. */
#ifndef LWIP_ACD
#define LWIP_ACD 1
#endif
