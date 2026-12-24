/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <tls.h>
#include <ldsodefs.h>
#include "xos_thread_tls.h"

size_t dl_tls_static_size, dl_tls_static_align;
static int allocate_calls, release_calls, fail_allocate;
static struct pthread *last;
static struct xos_thread_reservation kernel_reservation;
static int starts, aborts, expected_releases;
static dtv_t *reserved_dtv;
static int reject_static_modules;
#if defined SHARED && defined XOS_ONLINE_CLOSURE
static unsigned retired_releases, retired_seen[XOS_WORKER_DTV_RETIRE_SLOTS];
void __xos_dl_release_worker_dtv (void *pointer)
{
  uintptr_t index = (uintptr_t) pointer - 1;
  assert (index < XOS_WORKER_DTV_RETIRE_SLOTS && retired_seen[index]++ == 0);
  ++retired_releases;
}
#endif
void *__xos_dl_init_reserved_tls (void *tcb, dtv_t *dtv)
{
  if (reject_static_modules)
    return NULL;
  struct pthread *pd = tcb;
  assert (pd->header.self == pd && pd->header.dtv == NULL);
  reserved_dtv = dtv;
  return tcb;
}
xos_i64 __xos_thread_test_call (xos_u64 n, xos_u64 a, xos_u64 b)
{
  if (n == 38) {
    *(struct xos_thread_reservation *) (uintptr_t) b = kernel_reservation;
    return 0;
  }
  if (n == 39) {
    struct xos_thread_start_request *req = (void *) (uintptr_t) a;
    assert (req->thread_pointer == (uintptr_t) last);
    ++starts;
    return -2;
  }
  assert (n == 40 && a == kernel_reservation.tid && release_calls == expected_releases);
  ++aborts;
  return 0;
}
void *_dl_allocate_tls (void *tcb)
{
  struct pthread *p = tcb;
  ++allocate_calls;
  assert (p->header.self == p && p->header.tcb == p);
  assert (p->header.multiple_threads == 1 && p->setxid_futex == -1);
  assert (p->specific[0] == p->specific_1stblock && p->specific[1] == NULL);
  assert (p->header.dtv == NULL);
  if (fail_allocate) return NULL;
  p->header.dtv = &allocate_calls;
  last = p;
  return tcb;
}
void _dl_deallocate_tls (void *tcb, bool free_tcb)
{
  assert (tcb == last && !free_tcb && last->header.dtv == &allocate_calls);
  ++release_calls;
}
struct setup_context { struct pthread *pd; };
static xos_i64 setup (const struct xos_thread_reservation *r,
                      struct xos_thread_start_parameters *p, void *raw)
{
  struct setup_context *context = raw;
  int result = __xos_thread_tls_initialize (r, &context->pd);
  if (result != 0) return result;
  p->entry = 42; p->argument = 43; p->stack = 0x1000;
  p->thread_pointer = (uintptr_t) context->pd;
  return 0;
}
static void rollback (void *raw)
{
  struct setup_context *context = raw;
  if (context->pd != NULL) {
    __xos_thread_tls_release (context->pd);
    context->pd = NULL;
  }
}
int main (void)
{
  _Alignas(64) unsigned char region[4096];
  memset (region, 0xa5, sizeof region);
  struct xos_thread_reservation r = {0};
  r.tls_begin = (uintptr_t) region;
  r.tls_end = r.tls_begin + sizeof region;
  dl_tls_static_size = 512 + sizeof (struct pthread);
  dl_tls_static_align = 64;
  struct pthread *out = (struct pthread *) (uintptr_t) 1;
  r.tls_end = r.tls_begin + 64;
  assert (__xos_thread_tls_initialize (&r, &out) == -1);
  assert (out == (struct pthread *) (uintptr_t) 1 && allocate_calls == 0);
  r.tls_end = r.tls_begin + sizeof region;
  fail_allocate = 1;
  assert (__xos_thread_tls_initialize (&r, &out) == -2);
  assert (out == (struct pthread *) (uintptr_t) 1 && allocate_calls == 1 && release_calls == 0);
  fail_allocate = 0;
  assert (__xos_thread_tls_initialize (&r, &out) == 0);
  assert (out == last && allocate_calls == 2 && (uintptr_t) out % 64 == 0);
  __xos_thread_tls_release (out);
  assert (release_calls == 1);
  kernel_reservation = r;
  kernel_reservation.tid = 42;
  struct setup_context context = {0};
  struct xos_thread_launch_result result;
  expected_releases = 2;
  assert (__xos_thread_launch (65536, 4096, 0, setup, rollback, &context, &result) == -2);
  assert (release_calls == 2 && starts == 1 && aborts == 1 && context.pd == NULL && result.tid == 0);
  fail_allocate = 1;
  assert (__xos_thread_launch (65536, 4096, 0, setup, rollback, &context, &result) == -2);
  assert (release_calls == 2 && starts == 1 && aborts == 2 && context.pd == NULL && result.tid == 0);
#ifndef SHARED
  assert (__xos_thread_static_tls_initialize (&r, &out) == 0);
  assert ((uintptr_t) reserved_dtv >= (uintptr_t) out + sizeof (*out));
  assert ((uintptr_t) reserved_dtv % _Alignof (dtv_t) == 0);
  assert ((uintptr_t) (reserved_dtv + 3) <= r.tls_end);
  r.tls_end = (uintptr_t) (reserved_dtv + 3) - 1;
  assert (__xos_thread_static_tls_initialize (&r, &out) == -1);
  r.tls_end = r.tls_begin + sizeof region;
  reject_static_modules = 1;
  struct pthread *previous = out;
  assert (__xos_thread_static_tls_initialize (&r, &out) == -2 && out == previous);
#else
  int slots[XOS_WORKER_DTV_RETIRE_SLOTS];
  assert (XOS_WORKER_DTV_RETIRE_SLOTS == 128);
  for (unsigned i = 0; i < XOS_WORKER_DTV_RETIRE_SLOTS; ++i)
    {
      slots[i] = __xos_thread_tls_reserve ();
      assert (slots[i] == (int) i);
    }
  assert (__xos_thread_tls_reserve () == -1);
  __xos_thread_tls_cancel (slots[17]);
  assert (__xos_thread_tls_reserve () == slots[17]);
  assert (__xos_thread_tls_reserve () == -1);
  for (unsigned i = 0; i < XOS_WORKER_DTV_RETIRE_SLOTS; ++i)
    __xos_thread_tls_retire (slots[i], (void *) (uintptr_t) (i + 1));
  assert (retired_releases == 0);
  __xos_thread_tls_drain ();
  assert (retired_releases == XOS_WORKER_DTV_RETIRE_SLOTS);
  __xos_thread_tls_drain ();
  assert (retired_releases == XOS_WORKER_DTV_RETIRE_SLOTS);
  for (unsigned i = 0; i < XOS_WORKER_DTV_RETIRE_SLOTS; ++i)
    assert (__xos_thread_tls_reserve () == (int) i);
  assert (__xos_thread_tls_reserve () == -1);
  for (unsigned i = 0; i < XOS_WORKER_DTV_RETIRE_SLOTS; ++i)
    __xos_thread_tls_cancel (slots[i]);
#endif
}
