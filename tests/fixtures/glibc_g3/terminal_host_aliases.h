/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#include <errno.h>
#define __set_errno(value) (errno = (int) (value))
#define libc_hidden_def(name)
#define weak_alias(source, target)
#define __ioctl xos_test_ioctl
#define __select xos_test_select
