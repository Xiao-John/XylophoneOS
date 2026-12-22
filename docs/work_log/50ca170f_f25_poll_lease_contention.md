# F25 descriptor polling under Files lock contention

On main `e98110f`, an `EAGAIN` when acquiring the first descriptor's
lease could make `poll(0)` return before checking a ready file later in the
array. With a finite timeout, poll could spend the entire deadline retrying
that first lease. The nonblocking scan now attempts each unbound descriptor
once and reports known events. If nothing is ready, finite polls retry
under the original deadline. Acquired leases stay bound until return.
See the [Net2 readiness contract](../contracts/net_readiness_pages.md).

The production bridge fixture injects contention at the FD boundary. The
old implementation fails the new immediate mixed-descriptor case. The
updated fixture checks a ready file, an invalid FD, an unresolved immediate
poll, deadline expiry, lease cleanup, and readiness after a retry.
The normal host run and the ASan/UBSan run passed:

```sh
python3 tests/glibc_net2_socket_host.py
ASAN_OPTIONS=detect_leaks=0 python3 tests/glibc_net2_socket_host.py --sanitize
python3 tests/glibc_g3_files_host.py
```

The runtime environment prevented LeakSanitizer from running. Guest
qualification is pending.
