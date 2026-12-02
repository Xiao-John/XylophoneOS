/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xos/vm.h>

enum { page_bytes = 4096, data_pages = 257 };

__attribute__((section(".xos_cold_file_data"), aligned(page_bytes), used))
static const unsigned char file_payload[data_pages * page_bytes] = {
  [0] = 0x15, [page_bytes] = 0x26, [127 * page_bytes] = 0x37,
  [255 * page_bytes] = 0x48, [data_pages * page_bytes - 1] = 0x59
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

int
main (int argc, char **argv)
{
  require (argc == 3 && (!strcmp (argv[1], "paged") || !strcmp (argv[1], "eager")), "arguments");
  const int paged = !strcmp (argv[1], "paged");
  const struct xos_vm_capacity_info before = resident ("initial");
  const volatile unsigned char *data = file_payload;
  require (data[0] == 0x15 && data[data_pages * page_bytes - 1] == 0x59, "eager LOAD boundaries");
  require (data[page_bytes] == 0x26 && data[127 * page_bytes] == 0x37 &&
           data[255 * page_bytes] == 0x48, "three file data pages");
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
      require (data[128 * page_bytes] == 0, "cold page from moved original pin");
      require (resident ("renamed").other_committed_bytes ==
               touched.other_committed_bytes + page_bytes, "cold same-inode page stayed lazy");
      printf ("F22_D1_DATA_PIN %ju %jd\n", (uintmax_t) original.st_ino, (intmax_t) original.st_size);
    }
  puts ("F22_D1_DATA_PASS");
  return 0;
}
