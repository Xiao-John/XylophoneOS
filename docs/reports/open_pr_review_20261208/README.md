# Open PR review evidence

The flat manifest binds derived summaries of the 2026-12-08 review.
`qualification.json` records tool versions, source/build identities, host
checks, failures and remaining PRs. `pcm_guest.json`, `package_recovery.json`
and `smp_guest.json` preserve the actual tested image identities and finite
guest scope. The linked Linux CI retains its own independent execution log.

These summaries omit local absolute command paths and are explicitly derived;
they do not replace historical source reports or expand their qualifications.
