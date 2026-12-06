/* SPDX-License-Identifier: Apache-2.0 */
#include <netinet/in.h>
#include <string.h>
#include "xos_file_result.h"
#include "xos_net2_socket.h"

int
__connect (int fd, __CONST_SOCKADDR_ARG peer, socklen_t length)
{
#ifdef __USE_GNU
  const struct sockaddr *address = peer.__sockaddr__;
#else
  const struct sockaddr *address = peer;
#endif
  struct sockaddr_in target;
  if (!address) return xos_file_result (-EFAULT);
  if (length < sizeof (sa_family_t)) return xos_file_result (-EINVAL);
  sa_family_t family; memcpy (&family, address, sizeof (family));
  if (family == AF_INET6)
    {
      struct sockaddr_in6 target6;
      if (length < sizeof (target6)) return xos_file_result (-EINVAL);
      memcpy (&target6, address, sizeof (target6));
      if (!target6.sin6_port || target6.sin6_scope_id || target6.sin6_flowinfo) return xos_file_result (-EINVAL);
      return xos_file_result (__xos_net2_connect_ipv6_fd (fd, target6.sin6_addr.s6_addr, ntohs (target6.sin6_port)));
    }
  if (length < sizeof (target)) return xos_file_result (-EINVAL);
  memcpy (&target, address, sizeof (target));
  if (target.sin_family != AF_INET) return xos_file_result (-EAFNOSUPPORT);
  if (!target.sin_port) return xos_file_result (-EINVAL);
  return xos_file_result (__xos_net2_connect_fd (fd, ntohl (target.sin_addr.s_addr),
                                               ntohs (target.sin_port)));
}
weak_alias (__connect, connect)
libc_hidden_def (__connect)
