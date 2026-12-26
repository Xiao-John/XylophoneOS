/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#define _GNU_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xos/resource_capacity.h>
#ifdef __GLIBC__
#include <sys/resource.h>
#ifdef __stub_sysconf
#error "qualified glibc sysconf must not be exported as an always-failing stub"
#endif
#define FAMILY "glibc"
#define PREFIX "/gfd"
#else
#define FAMILY "native"
#define PREFIX "/nfd"
#endif

static int descriptors[XOS_DESCRIPTOR_CAPACITY];
#define CHECK(value) do { if (!(value)) { \
  printf("FD_PROFILE_FAIL family=%s line=%d errno=%d\n", FAMILY, __LINE__, errno); \
  return 1; } } while (0)

int main(void)
{
    const int limit = XOS_DESCRIPTOR_CAPACITY;
    const int count = limit - 4;
    CHECK(limit == 512);
    CHECK(sysconf(_SC_OPEN_MAX) == limit);
#ifdef __GLIBC__
    struct rlimit quota;
    CHECK(getdtablesize() == limit);
    CHECK(getrlimit(RLIMIT_NOFILE, &quota) == 0);
    CHECK(quota.rlim_cur == (rlim_t)limit && quota.rlim_max == (rlim_t)limit);
#endif
    for (int i = 0; i < count; ++i) {
        char path[32];
        CHECK(snprintf(path, sizeof(path), PREFIX "%03d", i) > 0);
        descriptors[i] = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
        CHECK(descriptors[i] >= 3 && descriptors[i] < limit - 1);
        char value = (char)('A' + i % 26), actual = 0;
        CHECK(write(descriptors[i], &value, 1) == 1);
        CHECK(lseek(descriptors[i], 0, SEEK_SET) == 0);
        CHECK(read(descriptors[i], &actual, 1) == 1 && actual == value);
    }
    CHECK(dup2(descriptors[0], limit - 1) == limit - 1);
    CHECK(fcntl(limit - 1, F_SETFD, FD_CLOEXEC) == 0);
    CHECK(fcntl(limit - 1, F_GETFD) == FD_CLOEXEC);
    errno = 0;
    CHECK(open(PREFIX "000", O_WRONLY | O_TRUNC) == -1 && errno == EMFILE);
    CHECK(lseek(limit - 1, 0, SEEK_SET) == 0);
    char actual = 0;
    CHECK(read(descriptors[0], &actual, 1) == 1 && actual == 'A');
    CHECK(lseek(limit - 1, 0, SEEK_CUR) == 1);
    CHECK(close(limit - 1) == 0);
    for (int i = 0; i < count; ++i) CHECK(close(descriptors[i]) == 0);
    int reused = open(PREFIX "000", O_RDONLY);
    CHECK(reused >= 3 && read(reused, &actual, 1) == 1 && actual == 'A');
    CHECK(close(reused) == 0);
    printf("FD_PROFILE_PASS family=%s distinct=%d high_fd=%d query=%d exhaustion_atomic alias_cloexec reclaim_reuse\n",
           FAMILY, count, limit - 1, limit);
    return 0;
}
