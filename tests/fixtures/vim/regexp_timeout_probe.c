/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#include <stdio.h>
#include <time.h>
#include "xos_regexp_timeout.h"

static struct timespec now;
static int failed;

static int
fake_clock(clockid_t clock_id, struct timespec *value)
{
    if (clock_id != CLOCK_MONOTONIC || failed)
        return -1;
    *value = now;
    return 0;
}

static int
check(int condition, const char *name)
{
    if (!condition)
    {
        printf("VIM_TIMEOUT_FAIL %s\n", name);
        return 0;
    }
    return 1;
}

int
main(void)
{
    struct xos_regexp_timeout timeout;

    now = (struct timespec){10, 990000000};
    xos_regexp_timeout_start(&timeout, 20, fake_clock);
    now = (struct timespec){11, 9999999};
    if (!check(!xos_regexp_timeout_expired(&timeout, fake_clock), "before")) return 1;
    now = (struct timespec){11, 10000000};
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "exact")) return 1;
    now = (struct timespec){11, 10000001};
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "after")) return 1;
    now = (struct timespec){10, 989999999};
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "backwards")) return 1;

    now = (struct timespec){20, 0};
    xos_regexp_timeout_start(&timeout, 5000, fake_clock);
    now = (struct timespec){24, 999999999};
    if (!check(!xos_regexp_timeout_expired(&timeout, fake_clock), "long_before")) return 1;
    now = (struct timespec){25, 0};
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "long_exact")) return 1;

    now = (struct timespec){30, 1};
    xos_regexp_timeout_start(&timeout, 0, fake_clock);
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "zero")) return 1;
    xos_regexp_timeout_start(&timeout, -1, fake_clock);
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "negative")) return 1;

    failed = 1;
    xos_regexp_timeout_start(&timeout, 100, fake_clock);
    failed = 0;
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "start_failure")) return 1;
    xos_regexp_timeout_start(&timeout, 100, fake_clock);
    failed = 1;
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "read_failure")) return 1;

    failed = 0;
    now = (struct timespec){31, 1000000000};
    xos_regexp_timeout_start(&timeout, 100, fake_clock);
    now = (struct timespec){31, 0};
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "invalid_start")) return 1;
    xos_regexp_timeout_start(&timeout, 100, fake_clock);
    now = (struct timespec){31, -1};
    if (!check(xos_regexp_timeout_expired(&timeout, fake_clock), "invalid_read")) return 1;

    puts("VIM_TIMEOUT_BOUNDARY_PASS cases=12");
    return 0;
}
