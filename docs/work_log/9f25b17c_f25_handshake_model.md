# F25 bounded wait handshake model

This host-only model accompanies the [F25 contract](../contracts/unified_readiness_f25.md).
It explores all five placements of one publication relative to a waiter's
observe, arm, recheck and block steps. Publication persists a wake after arming;
block consumes that wake or sleeps atomically. A deliberately broken variant
without the recheck demonstrates the publication-before-arm lost wake.
The model also enumerates all 24 orderings of readiness, cancellation, close
and timeout as competing terminal transitions, and checks that a stale wait
identity cannot affect the replacement.

Run `python3 tests/f25_wait_handshake_model.py`. This is an abstract sequential
interleaving model, not production code, a memory-model proof, or evidence of
kernel, SDK, guest or SMP behavior. It does not model multiple publishers,
buffer consumption, adapter registration, identity exhaustion, or resource
recovery. These remain acceptance work under F25; the single-publication model
assumes atomic operations and persistent wake delivery as implementation
obligations rather than establishing them for an actual scheduler.
