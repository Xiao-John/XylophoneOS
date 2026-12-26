/* SPDX-License-Identifier: LicenseRef-MITNC-1.0
   Public GNU pthread qualification of explicit sys52 mode 2. */
#define _GNU_SOURCE 1
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xos/resource.h>
#include <xos/sleep.h>
#include <xos/thread.h>

#define REQUIRE(expression) do { if (!(expression)) { \
  printf ("F06_PTHREAD_FAIL line=%d errno=%d\n", __LINE__, errno); \
  fflush (stdout); exit (1); } } while (0)
enum { capacity = 128, workers = capacity - 1 };
static const uintptr_t arena = 0x220000000000ULL;
static sem_t gate;
static pthread_key_t key;
static unsigned ready, destroyed, round_mode;
static _Thread_local unsigned tls_value = 73;
static _Thread_local unsigned tls_zero;
struct native_stats {
  uint32_t version, size;
  uint64_t reserved_header;
  uint32_t processes, threads, reserved, waiting, results, free_pages;
  uint32_t process_user_pages, process_kernel_stack_pages;
};
_Static_assert (sizeof (struct native_stats) == 48, "sys50 ABI");

static struct native_stats stats (void)
{
  struct native_stats value;
  long result;
  __asm__ volatile ("int $0x80" : "=a" (result)
                    : "a" (50L), "D" (&value), "S" (0L), "d" (0L)
                    : "memory", "cc");
  REQUIRE (result == 0 && value.version == 1 && value.size == sizeof (value));
  return value;
}
static uint64_t now (void)
{
  struct timespec value;
  REQUIRE (clock_gettime (CLOCK_MONOTONIC, &value) == 0);
  return (uint64_t) value.tv_sec * 1000000000ULL + value.tv_nsec;
}
static void destroy_value (void *argument)
{
  unsigned id = (unsigned) (uintptr_t) argument;
  REQUIRE (id >= 1 && id <= workers && tls_value == 1000 + id && tls_zero == id);
  __atomic_add_fetch (&destroyed, 1, __ATOMIC_RELEASE);
}
static void *worker (void *argument)
{
  unsigned id = (unsigned) (uintptr_t) argument;
  REQUIRE (tls_value == 73 && tls_zero == 0);
  tls_value = 1000 + id; tls_zero = id; errno = (int) (100 + id);
  REQUIRE (pthread_setspecific (key, argument) == 0 && pthread_getspecific (key) == argument);
  pthread_attr_t attribute;
  void *bottom;
  size_t size, guard;
  REQUIRE (pthread_getattr_np (pthread_self (), &attribute) == 0);
  REQUIRE (pthread_attr_getstack (&attribute, &bottom, &size) == 0 && size == 65536);
  REQUIRE ((uintptr_t) bottom >= arena && (uintptr_t) bottom + size <= arena + capacity * 4194304ULL);
  REQUIRE ((uintptr_t) &attribute >= (uintptr_t) bottom && (uintptr_t) &attribute < (uintptr_t) bottom + size);
  REQUIRE (pthread_attr_getguardsize (&attribute, &guard) == 0 && guard == 4096);
  REQUIRE (pthread_attr_destroy (&attribute) == 0);
  char name[16], expected[16] = { 'w', (char) ('0' + id / 100),
      (char) ('0' + id / 10 % 10), (char) ('0' + id % 10), 0 };
  REQUIRE (pthread_setname_np (pthread_self (), expected) == 0);
  REQUIRE (pthread_getname_np (pthread_self (), name, sizeof (name)) == 0 && strcmp (name, expected) == 0);
  REQUIRE ((unsigned long) pthread_gettid_np (pthread_self ()) == (unsigned long) pthread_self ());
  __atomic_add_fetch (&ready, 1, __ATOMIC_RELEASE);
  REQUIRE (sem_wait (&gate) == 0);
  if (round_mode == 2) {
    struct timespec duration = { 10, 0 }, remaining = { 0, 0 };
    REQUIRE (nanosleep (&duration, &remaining) == -1 && errno == EINTR);
    REQUIRE (remaining.tv_sec >= 0 && remaining.tv_sec <= 10);
  } else REQUIRE (errno == (int) (100 + id));
  REQUIRE (tls_value == 1000 + id && tls_zero == id);
  return (void *) (uintptr_t) (0x12340000UL + id);
}
static void wait_reclaimed (struct native_stats baseline)
{
  const uint64_t deadline = now () + 5000000000ULL;
  for (;;) {
    struct native_stats current = stats ();
    if (current.threads == baseline.threads && current.reserved == baseline.reserved &&
        current.results == baseline.results && current.process_user_pages == baseline.process_user_pages &&
        current.process_kernel_stack_pages == baseline.process_kernel_stack_pages &&
        current.free_pages == baseline.free_pages) return;
    if (now () >= deadline) {
      printf ("F06_RECLAIM free=%u/%u threads=%u/%u user_pages=%u/%u kernel_stacks=%u/%u reserved=%u results=%u\n",
              current.free_pages, baseline.free_pages, current.threads, baseline.threads,
              current.process_user_pages, baseline.process_user_pages,
              current.process_kernel_stack_pages, baseline.process_kernel_stack_pages,
              current.reserved, current.results);
      REQUIRE (0);
    }
    REQUIRE (sched_yield () == 0);
  }
}
int main (void)
{
  puts ("F06_PTHREAD_BEGIN explicit_high_arena");
  REQUIRE (xos_thread_configure (128) == -2 && xos_thread_configure_extended (129) == -2);
  REQUIRE (xos_thread_configure_extended (128) == 0);
  struct xos_resource_limits limits;
  REQUIRE (xos_query_resource_limits (&limits) == 0 && limits.process_threads == capacity &&
           limits.owned_threads == 1 && (limits.flags & XOS_RESOURCE_EXTENDED_THREADS));
  REQUIRE (pthread_key_create (&key, destroy_value) == 0 && sem_init (&gate, 0, 0) == 0);
  REQUIRE (pthread_setname_np (pthread_self (), "f06-main") == 0);
  struct native_stats baseline = stats ();
  REQUIRE (baseline.threads == 1 && baseline.results == 0 && baseline.reserved == 0);
  pthread_t ids[workers], previous = 0;
  for (round_mode = 0; round_mode < 3; ++round_mode) {
    __atomic_store_n (&ready, 0, __ATOMIC_RELEASE);
    pthread_attr_t attribute;
    REQUIRE (pthread_attr_init (&attribute) == 0);
    REQUIRE (pthread_attr_setstacksize (&attribute, 65536) == 0 &&
             pthread_attr_setguardsize (&attribute, 4096) == 0);
    for (unsigned index = 0; index < workers; ++index) {
      REQUIRE (pthread_attr_setdetachstate (&attribute,
          round_mode == 1 && !(index % 2) ? PTHREAD_CREATE_DETACHED : PTHREAD_CREATE_JOINABLE) == 0);
      REQUIRE (pthread_create (&ids[index], &attribute, worker, (void *) (uintptr_t) (index + 1)) == 0);
      REQUIRE (ids[index] != previous);
      if (round_mode == 1 && index % 2) REQUIRE (pthread_detach (ids[index]) == 0);
    }
    const uint64_t ready_deadline = now () + 5000000000ULL;
    while (__atomic_load_n (&ready, __ATOMIC_ACQUIRE) != workers) {
      REQUIRE (now () < ready_deadline); REQUIRE (sched_yield () == 0);
    }
    struct native_stats full = stats ();
    REQUIRE (full.threads == capacity && full.reserved == 0);
    REQUIRE (xos_query_resource_limits (&limits) == 0 && limits.owned_threads == capacity &&
             limits.process_threads == capacity && (limits.flags & XOS_RESOURCE_THREADS_FIXED));
    pthread_t overflow = (pthread_t) 0x12345678UL;
    REQUIRE (pthread_create (&overflow, &attribute, worker, (void *) 1) == EAGAIN &&
             overflow == (pthread_t) 0x12345678UL);
    struct native_stats rejected = stats ();
    REQUIRE (rejected.threads == full.threads && rejected.reserved == full.reserved &&
             rejected.results == full.results && rejected.free_pages == full.free_pages &&
             rejected.process_user_pages == full.process_user_pages &&
             rejected.process_kernel_stack_pages == full.process_kernel_stack_pages);
    REQUIRE (xos_thread_configure_extended (127) == -6 && xos_thread_configure (32) == -6);
    errno = EDOM;
    REQUIRE (pthread_cancel (ids[0]) == ENOTSUP && errno == EDOM);
    REQUIRE (pthread_attr_destroy (&attribute) == 0);
    for (unsigned index = 0; index < workers; ++index) REQUIRE (sem_post (&gate) == 0);
    if (round_mode == 2) {
      struct xos_sleep_ticket tickets[workers];
      const uint64_t deadline = now () + 5000000000ULL;
      for (unsigned index = 0; index < workers; ++index) {
        int result;
        while ((result = xos_sleep_query (ids[index], &tickets[index])) == ESRCH) {
          REQUIRE (now () < deadline); REQUIRE (sched_yield () == 0);
        }
        REQUIRE (result == 0 && tickets[index].tid == (uint64_t) ids[index]);
      }
      for (unsigned index = 0; index < workers; ++index)
        REQUIRE (xos_sleep_interrupt (&tickets[index]) == 0);
    }
    if (round_mode != 1)
      for (unsigned index = 0; index < workers; ++index) {
        void *value = NULL;
        REQUIRE (pthread_join (ids[index], &value) == 0 && value == (void *) (uintptr_t) (0x12340001UL + index));
      }
    wait_reclaimed (baseline);
    REQUIRE (__atomic_load_n (&destroyed, __ATOMIC_ACQUIRE) == (round_mode + 1) * workers);
    for (unsigned index = 0; index < workers; ++index) {
      char name[16];
      REQUIRE (pthread_gettid_np (ids[index]) == -1 && pthread_join (ids[index], NULL) == ESRCH);
      REQUIRE (pthread_getname_np (ids[index], name, sizeof (name)) == ESRCH);
    }
    previous = ids[0];
    printf ("F06_PTHREAD_PASS round=%u threads=128 overflow_atomic tls_tsd_names_guard stale_tid exact_reclaim\n", round_mode);
  }
  REQUIRE (tls_value == 73 && tls_zero == 0);
  REQUIRE (pthread_key_delete (key) == 0 && sem_destroy (&gate) == 0);
  puts ("F06_PTHREAD_PASS join detach interruptible_sleep pthread_cancel_explicit_enotsup complete");
  return 0;
}
