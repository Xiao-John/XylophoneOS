/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
/* Public query implementations are compiled under private host-test names. */
#include <errno.h>
#include <stdio.h>
#include <sys/resource.h>
#include <xos/resource_capacity.h>

int xos_test_getrlimit(enum __rlimit_resource, struct rlimit *);
int xos_test_getdtablesize(void);

#define CHECK(condition) do { if (!(condition)) { \
  fprintf(stderr, "FAIL descriptor query line=%d errno=%d\n", __LINE__, errno); \
  return 1; } } while (0)

int main(void)
{
  struct rlimit result = {17, 19};
  CHECK(xos_test_getdtablesize() == XOS_DESCRIPTOR_CAPACITY);
  CHECK(xos_test_getrlimit(RLIMIT_NOFILE, &result) == 0);
  CHECK(result.rlim_cur == XOS_DESCRIPTOR_CAPACITY);
  CHECK(result.rlim_max == XOS_DESCRIPTOR_CAPACITY);
  errno = 0;
  CHECK(xos_test_getrlimit(RLIMIT_NOFILE, NULL) == -1 && errno == EFAULT);
  result = (struct rlimit){17, 19};
  errno = 0;
  CHECK(xos_test_getrlimit(RLIMIT_CPU, &result) == -1 && errno == ENOSYS);
  CHECK(result.rlim_cur == 17 && result.rlim_max == 19);
  errno = 0;
  CHECK(xos_test_getrlimit(RLIM_NLIMITS, &result) == -1 && errno == EINVAL);
  CHECK(result.rlim_cur == 17 && result.rlim_max == 19);
  CHECK(XOS_FILE_OBJECT_CAPACITY >= XOS_DESCRIPTOR_CAPACITY);
  printf("FD_QUERY_PASS descriptors=%d file_objects=%d files_handles=%d files_descriptions=%d checks=10\n",
         XOS_DESCRIPTOR_CAPACITY, XOS_FILE_OBJECT_CAPACITY, XOS_FILE_HANDLE_CAPACITY,
         XOS_FILE_DESCRIPTION_CAPACITY);
  return 0;
}
