/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#include "sparse_bss.h"

static _Alignas (sparse_bss_page_bytes) volatile unsigned char pages[sparse_bss_bytes];

volatile unsigned char *
online_sparse_bss (void)
{
  return pages;
}
