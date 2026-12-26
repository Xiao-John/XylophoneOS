// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Measure regular-file stat through the native libc with a fixed current directory.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Target newlib hides POSIX clock declarations even though XOS implements them.
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
int clock_gettime(clockid_t, struct timespec *);
#endif

enum { deep_depth = 12, warmup_calls = 16, batch_calls = 512, batches = 7 };
static const char shallow[] = "d/payload";

static int fail(const char *stage) {
    fprintf(stderr, "FS05_RELATIVE_STAT_FAIL %s errno=%d\n", stage, errno);
    return 1;
}

static int64_t monotonic_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return -1;
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static int create_file(const char *path, ino_t *identity) {
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    const ssize_t written = write(fd, "x", 1);
    if (close(fd) != 0 || written != 1) return -1;
    struct stat info;
    if (stat(path, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size != 1) return -1;
    *identity = info.st_ino;
    return 0;
}

static int same_file(const char *path, ino_t identity) {
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode) &&
           info.st_size == 1 && info.st_ino == identity;
}

static int sample(const char *path, ino_t identity, int depth, int index) {
    const int64_t start = monotonic_ns();
    for (int call = 0; call < batch_calls; ++call) {
        if (!same_file(path, identity)) return fail("sample_stat");
    }
    const int64_t end = monotonic_ns();
    if (start < 0 || end < start) return fail("sample_clock");
    printf("FS05_RELATIVE_STAT_SAMPLE %d %d %d %lld\n", depth, index, batch_calls,
           (long long)(end - start));
    return 0;
}

int main(void) {
    if (mkdir("fs05-stat", 0700) != 0 || chdir("fs05-stat") != 0) return fail("cwd");
    char directories[deep_depth * 2 + 1] = "";
    for (int depth = 0; depth < deep_depth; ++depth) {
        directories[depth * 2] = 'd';
        if (mkdir(directories, 0700) != 0) return fail("mkdir");
        directories[depth * 2 + 1] = '/';
    }
    char deep[deep_depth * 2 + sizeof("payload")];
    if (snprintf(deep, sizeof(deep), "%spayload", directories) != (int)sizeof(deep) - 1)
        return fail("deep_path");
    const char *paths[] = {shallow, deep};
    const int depths[] = {1, deep_depth};
    ino_t identities[2];
    for (int file = 0; file < 2; ++file) {
        if (create_file(paths[file], &identities[file]) != 0) return fail("prepare_file");
        for (int call = 0; call < warmup_calls; ++call) {
            if (!same_file(paths[file], identities[file])) return fail("warmup_stat");
        }
    }
    if (identities[0] == identities[1]) return fail("file_identity");
    for (int batch = 0; batch < batches; ++batch) {
        for (int position = 0; position < 2; ++position) {
            const int file = (batch + position) % 2;
            if (sample(paths[file], identities[file], depths[file], batch) != 0) return 1;
        }
    }
    puts("FS05_RELATIVE_STAT_PASS");
    return 0;
}
