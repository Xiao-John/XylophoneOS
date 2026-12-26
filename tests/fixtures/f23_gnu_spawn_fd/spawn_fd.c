// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(test) do { \
    if (!(test)) { \
        fprintf(stderr, "GNU_SPAWN_FD_FAIL line=%d errno=%d: %s\n", __LINE__, errno, #test); \
        exit(1); \
    } \
} while (0)

enum { source_fd = 3, child_input = 8, child_output = 9, cloexec_alias = 7, max_profile_fds = 512 };
static const char source_path[] = "/data/f23_spawn_fd";
static const pid_t untouched_pid = (pid_t)-1234;

static int read_byte(int fd)
{
    char byte;
    CHECK(read(fd, &byte, 1) == 1);
    return (unsigned char)byte;
}

static void read_exact(int fd, char *bytes, size_t size)
{
    while (size != 0) {
        ssize_t received = read(fd, bytes, size);
        CHECK(received > 0);
        bytes += received;
        size -= (size_t)received;
    }
}

static void check_eof(int fd)
{
    char byte;
    CHECK(read(fd, &byte, 1) == 0);
}

static int descriptor_count(int limit)
{
    int count = 0;
    for (int fd = 0; fd < limit; ++fd) {
        if (fcntl(fd, F_GETFD) != -1)
            ++count;
        else
            CHECK(errno == EBADF);
    }
    return count;
}

static void child(int expected_rows, int high, int mixed, bool legacy)
{
    /* Older libc may lack _SC_OPEN_MAX. Scan every supported FD slot so
       the legacy case also finds unexpected descriptors above FD 31. */
    long limit = legacy ? max_profile_fds : sysconf(_SC_OPEN_MAX);
    CHECK(limit > high && limit <= max_profile_fds);
    CHECK(descriptor_count((int)limit) == expected_rows);
    CHECK(fcntl(high, F_GETFD) == 0);
    CHECK(fcntl(source_fd, F_GETFL) == O_RDONLY);
    CHECK(fcntl(high, F_SETFL, O_RDONLY | O_NONBLOCK) == 0);
    CHECK(fcntl(source_fd, F_GETFL) == (O_RDONLY | O_NONBLOCK));
    CHECK(fcntl(source_fd, F_SETFL, O_RDONLY) == 0);
    CHECK(read_byte(high) == 'B');
    CHECK(read_byte(source_fd) == 'C');

    if (mixed) {
        struct stat info;
        char message[4];
        CHECK(fcntl(5, F_GETFD) == -1 && errno == EBADF);
        CHECK(fcntl(6, F_GETFD) == -1 && errno == EBADF);
        CHECK(fcntl(cloexec_alias, F_GETFD) == -1 && errno == EBADF);
        CHECK(fstat(child_input, &info) == 0 && S_ISFIFO(info.st_mode));
        CHECK(fstat(child_output, &info) == 0 && S_ISFIFO(info.st_mode));
        read_exact(child_input, message, sizeof message);
        CHECK(memcmp(message, "PIPE", sizeof message) == 0);
        check_eof(child_input);
        CHECK(close(child_input) == 0);
        CHECK(write(child_output, "OK", 2) == 2);
        CHECK(close(child_output) == 0);
    }
}

static void aliases(int rows, int high, int mixed)
{
    int inherited = mixed ? 6 : 4;
    CHECK(inherited < rows);
    CHECK(dup2(source_fd, high) == high);
    ++inherited;
    for (int fd = source_fd + 1; inherited < rows; ++fd) {
        CHECK(fd <= high);
        if (fd == high || (mixed && fd >= 5 && fd <= child_output))
            continue;
        CHECK(dup2(source_fd, fd) == fd);
        ++inherited;
    }
}

static void close_aliases(int high)
{
    for (int fd = source_fd; fd <= high; ++fd)
        if (close(fd) != 0)
            CHECK(errno == EBADF);
}

static void run_case(char *path, int rows, int high, int mixed, bool legacy)
{
    char row_arg[16], high_arg[16];
    CHECK(snprintf(row_arg, sizeof row_arg, "%d", rows) > 0);
    CHECK(snprintf(high_arg, sizeof high_arg, "%d", high) > 0);
    char *args[] = {path, legacy ? "legacy-child" : "child",
                    row_arg, high_arg, mixed ? "1" : "0", NULL};
    char *env[] = {NULL};
    int input[2], output[2];

    CHECK(open(source_path, O_RDONLY) == source_fd);
    CHECK(read_byte(source_fd) == 'A');
    if (mixed) {
        CHECK(pipe2(input, O_CLOEXEC) == 0);
        CHECK(pipe2(output, O_CLOEXEC) == 0);
        CHECK(input[0] == 4 && input[1] == 5 && output[0] == 6 && output[1] == 7);
        CHECK(dup2(input[0], child_input) == child_input);
        CHECK(dup2(output[1], child_output) == child_output);
        CHECK(close(input[0]) == 0 && close(output[1]) == 0);
        CHECK(fcntl(source_fd, F_DUPFD_CLOEXEC, cloexec_alias) == cloexec_alias);
    }
    aliases(rows, high, mixed);
    CHECK(descriptor_count(high + 1) == rows + (mixed ? 3 : 0));
    if (rows == sysconf(_SC_OPEN_MAX))
        CHECK(fcntl(source_fd, F_DUPFD, 0) == -1 && errno == EMFILE);

    pid_t pid = untouched_pid;
    int result = posix_spawn(&pid, path, NULL, NULL, args, env);
    if (result != 0)
        fprintf(stderr, "GNU_SPAWN_FD spawn rows=%d fd=%d error=%d\n", rows, high, result);
    CHECK(result == 0 && pid > 0);
    if (mixed) {
        char reply[2];
        CHECK(close(child_input) == 0 && close(child_output) == 0);
        CHECK(write(input[1], "PIPE", 4) == 4);
        CHECK(close(input[1]) == 0);
        read_exact(output[0], reply, sizeof reply);
        CHECK(memcmp(reply, "OK", sizeof reply) == 0);
        check_eof(output[0]);
        CHECK(close(output[0]) == 0);
        CHECK(fcntl(cloexec_alias, F_GETFD) == FD_CLOEXEC);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(read_byte(source_fd) == 'D');
    if (mixed)
        CHECK(read_byte(cloexec_alias) == 'E');
    close_aliases(high);
    CHECK(descriptor_count(high + 1) == 3);
}

static void check_spawn_refused(char *target, char *args[], int expected_error)
{
    char *env[] = {NULL};
    pid_t pid = untouched_pid;
    int result = posix_spawn(&pid, target, NULL, NULL, args, env);
    if (result != expected_error)
        fprintf(stderr, "GNU_SPAWN_FD refusal expected=%d error=%d\n", expected_error, result);
    CHECK(result == expected_error);
    CHECK(pid == untouched_pid);
    int status = 0x12345678;
    CHECK(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD && status == 0x12345678);
}

static void refuse(char *target, int oversized_args, int limit)
{
    /* These strings fit alone. The 33 descriptor rows push startup past 16 KiB. */
    char wide_arg[244];
    char *args[65] = {target, "unexpected", NULL};
    if (oversized_args) {
        memset(wide_arg, 'a', sizeof wide_arg - 1);
        wide_arg[sizeof wide_arg - 1] = '\0';
        for (int i = 1; i < 64; ++i)
            args[i] = wide_arg;
    }
    CHECK(open(source_path, O_RDONLY) == source_fd);
    aliases(33, 32, 0);
    check_spawn_refused(target, args, oversized_args ? E2BIG : ENOTSUP);
    CHECK(descriptor_count(limit) == 33 && read_byte(source_fd) == 'A');
    CHECK(read_byte(32) == 'B');
    close_aliases(32);
}

static void refuse_legacy_sparse_indices(char *target, int limit)
{
    char *args[] = {target, "unexpected", NULL};
    CHECK(open(source_path, O_RDONLY) == source_fd);
    CHECK(dup2(source_fd, 32) == 32);
    check_spawn_refused(target, args, ENOTSUP);
    CHECK(descriptor_count(limit) == 5 && read_byte(32) == 'A' && read_byte(source_fd) == 'B');
    close_aliases(32);

    /* Independent opens occupy distinct object slots. Retain the last object
       at FD 3 and free the intermediate slots, leaving only low FDs. */
    for (int fd = source_fd; fd <= 32; ++fd)
        CHECK(open(source_path, O_RDONLY) == fd);
    CHECK(dup2(32, source_fd) == source_fd);
    for (int fd = source_fd + 1; fd <= 32; ++fd)
        CHECK(close(fd) == 0);
    CHECK(descriptor_count(limit) == 4);
    check_spawn_refused(target, args, ENOTSUP);
    CHECK(descriptor_count(limit) == 4 && read_byte(source_fd) == 'A');
    CHECK(close(source_fd) == 0);
}

int main(int argc, char **argv)
{
    if (argc == 5) {
        bool legacy = strcmp(argv[1], "legacy-child") == 0;
        CHECK(legacy || strcmp(argv[1], "child") == 0);
        child(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), legacy);
        return 0;
    }
    CHECK((argc == 3 || argc == 4) && strcmp(argv[1], "parent") == 0 && argv[0][0] == '/');
    int limit = atoi(argv[2]);
    CHECK(limit == 256 || limit == 512);
    CHECK(sysconf(_SC_OPEN_MAX) == limit && descriptor_count(limit) == 3);

    if (argc == 4) {
        run_case(argv[3], 32, 31, 0, true);
        refuse(argv[3], 0, limit);
        puts("GNU_SPAWN_FD_LEGACY rows=32 limit_rejection=ENOTSUP");
        refuse_legacy_sparse_indices(argv[3], limit);
        puts("GNU_SPAWN_FD_LEGACY_SPARSE fd_rejection=ENOTSUP object_rejection=ENOTSUP");
    }
    refuse(argv[0], 1, limit);
    puts("GNU_SPAWN_FD_PACKING error=E2BIG");
    run_case(argv[0], 32, limit - 1, 1, false);
    printf("GNU_SPAWN_FD_PASS rows=32 high=%d mixed=1\n", limit - 1);
    run_case(argv[0], 33, limit - 1, 1, false);
    printf("GNU_SPAWN_FD_PASS rows=33 high=%d mixed=1\n", limit - 1);
    run_case(argv[0], limit, limit - 1, 0, false);
    printf("GNU_SPAWN_FD_PASS rows=%d high=%d mixed=0\n", limit, limit - 1);
    puts("GNU_SPAWN_FD_OK");
    return 0;
}
