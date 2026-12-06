# F28 concurrent ARP neighbor queue

The minimal real F28 guest exposed a native profile omission after link
recovery. Both independent roots reached a new epoch and sent their UDP
challenge before the common neighbor's ARP response arrived. Only the second
datagram appeared on the Ethernet capture; the first root timed out. The
profile configured 24 ARP queue records and a 24-packet neighbor bound but did
not enable `ARP_QUEUEING`, whose upstream default retains only one packet per
unresolved neighbor. The old image was `9eae4475195150e2`; the failed capture's
SHA256 is `3b41bba65a89c1515502235f4d05f3bbea46489b15eb5dacd73af43d272cdff1`.

The native profile now explicitly enables that queue. The global 24-record
pool and per-neighbor 24-packet bound remain finite; legacy raw diagnostics
keep their existing profile. No protocol layout, egress right, replay behavior
or reliable-delivery promise for UDP changes.

The new `concurrent_neighbor_resolution` fixture runs the actual service core,
lwIP UDP/ARP and packet peer. Two independently authenticated roots enqueue
different datagrams before any ARP answer. One real answer must deliver both
exact echoes to their own connections. The pinned-lwIP host runner passed all
41 cases plus the two production-loop cases with this production profile.

The target compiler also exposed three strictly mechanical warning issues:
a quota loop variable shadowed its record type, two callbacks shadowed the
outer return code, and IPv6 address indices used a wider type than lwIP's
signed-byte interface. They now use distinct local names and the API's index
type; the production translation units pass the locked target compiler with
`-Wconversion -Wshadow -Werror`. These corrections change no ownership rule.

The original four-case guest continues against a rebuilt image; this module's
host results do not claim the later guest outcome. The failed observation and
successful follow-up are retained in the separate final F28 evidence record.
