// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Exercise and time file growth through the public libc and native Files paths.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Target newlib hides POSIX clock declarations even though XOS implements them.
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
int clock_gettime(clockid_t, struct timespec *);
#endif

static const char path[] = "/zero_fill_trial";
static const unsigned char prefix[] = {0x2a, 0x7b, 0xc1, 0xf3};
static const unsigned char payload = 0x95;
static const off_t growth = 4 * 1024 * 1024 + 17;
static unsigned char buffer[4096];

static int fail(const char *mode, const char *stage) {
    fprintf(stderr, "FS07_ZERO_FILL_FAIL %s %s errno=%d\n", mode, stage, errno);
    return -1;
}

static int64_t monotonic_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return -1;
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static int verify(int fd, off_t length, int hole_write) {
    off_t checked = 0;
    while (checked < length) {
        ssize_t got = read(fd, buffer, sizeof(buffer));
        if (got <= 0 || got > length - checked) return -1;
        for (ssize_t i = 0; i < got; ++i) {
            off_t position = checked + i;
            unsigned char expected = 0;
            if (position < (off_t)sizeof(prefix)) expected = prefix[position];
            if (hole_write && position == length - 1) expected = payload;
            if (buffer[i] != expected) return -1;
        }
        checked += got;
    }
    return read(fd, buffer, 1) == 0 ? 0 : -1;
}

static int trial(int hole_write, int sample) {
    const char *mode = hole_write ? "hole_write" : "ftruncate";
    const off_t length = (off_t)sizeof(prefix) + growth + hole_write;
    const off_t initial_offset = hole_write ? length - 1 : 2;
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0 || write(fd, prefix, sizeof(prefix)) != (ssize_t)sizeof(prefix) ||
        lseek(fd, initial_offset, SEEK_SET) != initial_offset)
        return fail(mode, "prepare");

    const int64_t begin = monotonic_ns();
    const ssize_t result = hole_write ? write(fd, &payload, 1) : ftruncate(fd, length);
    const int64_t end = monotonic_ns();
    if (result != hole_write || begin < 0 || end < begin) return fail(mode, "grow");

    struct stat info;
    const off_t final_offset = hole_write ? length : initial_offset;
    if (fstat(fd, &info) != 0 || info.st_size != length ||
        lseek(fd, 0, SEEK_CUR) != final_offset || lseek(fd, 0, SEEK_SET) != 0)
        return fail(mode, "length_or_offset");
    if (verify(fd, length, hole_write) != 0) return fail(mode, "content_or_eof");
    if (close(fd) != 0 || unlink(path) != 0) return fail(mode, "cleanup");

    printf("FS07_ZERO_FILL_SAMPLE %s %d %lld\n", mode, sample, (long long)(end - begin));
    return 0;
}

int main(void) {
    for (int sample = 0; sample < 7; ++sample) {
        if (trial(0, sample) != 0 || trial(1, sample) != 0) return 1;
    }
    puts("FS07_ZERO_FILL_PASS");
    return 0;
}
