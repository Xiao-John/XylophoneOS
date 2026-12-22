/* SPDX-License-Identifier: Apache-2.0 */
#include <netinet/in.h>
#include <fcntl.h>
#include "xos_file_result.h"

int
__socket (int domain, int type, int protocol)
{
  if (domain != AF_INET && domain != AF_INET6) return xos_file_result (-EAFNOSUPPORT);
  const int kind = type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK);
  if (kind != SOCK_STREAM && kind != SOCK_DGRAM) return xos_file_result (-EOPNOTSUPP);
  if (protocol != 0 && protocol != (kind == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP))
    return xos_file_result (-EPROTONOSUPPORT);
  return xos_file_result (__xos_file_socket_family (((type & SOCK_CLOEXEC) ? O_CLOEXEC : 0)
                                              | ((type & SOCK_NONBLOCK) ? O_NONBLOCK : 0), domain, kind));
}
libc_hidden_def (__socket)
weak_alias (__socket, socket)
