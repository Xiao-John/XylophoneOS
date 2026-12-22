/* SPDX-License-Identifier: LicenseRef-MITNC-1.0
   Compile production libc routines under private names on the host. */
#include <errno.h>
#define __set_errno(value) (errno = (value))
#define libc_hidden_def(name)
#define weak_alias(source, target)
#define __writev xos_test_writev

#ifdef __APPLE__
/* glibc names this argument type; Darwin exposes the same constants as ints. */
#include <sys/resource.h>
enum __rlimit_resource {
    xos_test_rlimit_invalid = -1,
    xos_test_rlimit_count = RLIM_NLIMITS
};
#endif
