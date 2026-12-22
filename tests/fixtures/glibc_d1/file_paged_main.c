/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#define _GNU_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xos/vm.h>

enum {
  page_bytes = 4096, data_pages = 3073,
  first_data_page = 1, middle_data_page = data_pages / 2, near_end_data_page = data_pages - 2
};

__attribute__((section(".xos_cold_file_data"), aligned(page_bytes), used))
static const unsigned char file_payload[data_pages * page_bytes] = {
  [0] = 0x15, [first_data_page * page_bytes] = 0x26,
  [middle_data_page * page_bytes] = 0x37, [near_end_data_page * page_bytes] = 0x48,
  [data_pages * page_bytes - 1] = 0x59
};

static void
require (int good, const char *checkpoint)
{
  if (!good)
    {
      printf ("F22_D1_DATA_FAIL %s errno=%d\n", checkpoint, errno);
      fflush (stdout);
      _exit (90);
    }
}

static struct xos_vm_capacity_info
resident (const char *stage)
{
  struct xos_vm_capacity_info info;
  require (xos_vm_capacity (&info) == 0 && info.page_size == page_bytes, "VM query");
  printf ("F22_D1_DATA_VM %s %" PRIu64 " %" PRIu64 " %" PRIu64 " %u\n", stage,
          info.anonymous_committed_bytes, info.other_reserved_bytes, info.other_committed_bytes,
          info.other_used);
  return info;
}

static void
wait_for_provider_revocation (const char *gate, const volatile unsigned char *data)
{
  const uintptr_t cold = (uintptr_t) (data + middle_data_page * page_bytes);
  require (data[first_data_page * page_bytes] == 0x26, "warm retained byte");
  const struct xos_vm_capacity_info warm = resident ("warm");
  printf ("F22_D1_DATA_WARM %jd %" PRIxPTR "\n", (intmax_t) getpid (), cold);
  fflush (stdout);
  struct stat state;
  struct timespec started, current;
  require (clock_gettime (CLOCK_MONOTONIC, &started) == 0, "revocation deadline start");
  while (stat (gate, &state))
    {
      const struct timespec pause = {0, 20000000};
      require (errno == ENOENT && nanosleep (&pause, NULL) == 0, "waiting for revocation");
      require (clock_gettime (CLOCK_MONOTONIC, &current) == 0 &&
               current.tv_sec - started.tv_sec < 20, "revocation deadline");
    }
  require (data[first_data_page * page_bytes] == 0x26 &&
           resident ("after_revocation").other_committed_bytes == warm.other_committed_bytes,
           "warm page remains readable after provider exit");
  puts ("F22_D1_DATA_WARM_SURVIVED");
  fflush (stdout);
  (void) data[middle_data_page * page_bytes];
  require (0, "cold access completed after provider exit");
}

int
main (int argc, char **argv)
{
  require (argc == 3, "arguments");
  require (setvbuf (stdout, NULL, _IONBF, 0) == 0, "unbuffered console");
  require (printf ("F22_D1_DATA_CONSOLE %" PRIu64 " %" PRIu64 " %" PRIu64 " %u\n",
                   UINT64_C (0), UINT64_C (0), UINT64_C (0), 0U) > 0,
           "warm console formatting");
  const volatile unsigned char *data = file_payload;
  if (!strcmp (argv[1], "revoke"))
    wait_for_provider_revocation (argv[2], data);
  const int paged = !strcmp (argv[1], "paged");
  require (paged || !strcmp (argv[1], "eager"), "mode");
  const struct xos_vm_capacity_info before = resident ("initial");
  require (data[first_data_page * page_bytes] == 0x26 &&
           data[middle_data_page * page_bytes] == 0x37 &&
           data[near_end_data_page * page_bytes] == 0x48, "three file data pages");
  const struct xos_vm_capacity_info touched = resident ("touched");
  require (touched.other_committed_bytes == before.other_committed_bytes
           + (paged ? 3 * page_bytes : 0), "exact lazy resident delta");
  require (touched.other_used == before.other_used &&
           touched.other_reserved_bytes == before.other_reserved_bytes, "stable mapping boundaries");

  if (paged)
    {
      require (rename (argv[0], argv[2]) == 0, "renamed pinned main source");
      struct stat original, after;
      require (stat (argv[2], &original) == 0 && original.st_size > (off_t) sizeof (file_payload),
               "pin identity before attempted truncation");
      errno = 0;
      int fd = open (argv[2], O_WRONLY | O_TRUNC);
      require (fd == -1 && errno == EBUSY, "live pin rejected truncation");
      require (stat (argv[2], &after) == 0 && after.st_ino == original.st_ino &&
               after.st_size == original.st_size, "rejected truncation preserved inode and size");
      fd = open (argv[2], O_RDONLY);
      unsigned char magic[4];
      require (fd >= 0 && read (fd, magic, sizeof (magic)) == sizeof (magic) &&
               !memcmp (magic, "\177ELF", sizeof (magic)) && close (fd) == 0,
               "rejected truncation preserved the ELF bytes");
      require (data[(middle_data_page + 1) * page_bytes] == 0, "cold page from moved original pin");
      require (resident ("renamed").other_committed_bytes ==
               touched.other_committed_bytes + page_bytes, "cold same-inode page stayed lazy");
      printf ("F22_D1_DATA_PIN %ju %jd\n", (uintmax_t) original.st_ino, (intmax_t) original.st_size);
    }
  require (data[0] == 0x15 && data[data_pages * page_bytes - 1] == 0x59, "file data boundaries");
  puts ("F22_D1_DATA_PASS");
  return 0;
}
