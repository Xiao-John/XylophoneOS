# f3ff3247 · F28/F29 ordered mainline integration

Date: 2026-12-06.

The user authorized merging this batch in dependency order. The starting main
was 931a1d4a45beb8335f091d3c13ef81362e9c354f. All eighteen module PRs now target
main and are closed with merged=true. Their final integration commit is
c7476271b723cb1118583bec3dddf39f0e41c244.

## Actual merge order

| Order | PR | Merge commit |
|---|---|---|
| 1 | [#557](https://github.com/Xiao-John/XylophoneOS/pull/557) | 1f4c1733bf540eaaf90ad51bc61a7adfcaeb8cbb |
| 2 | [#566](https://github.com/Xiao-John/XylophoneOS/pull/566) | 3e9a7986a2eaedcdadcb64f760aa2b0a8bb9ba18 |
| 3 | [#574](https://github.com/Xiao-John/XylophoneOS/pull/574) | 98c966bbdabbc7a0a2a5a83c6b6a73c6a54fb7cc |
| 4 | [#576](https://github.com/Xiao-John/XylophoneOS/pull/576) | 470e7f987dc0f0bc9ce422257b6eb3374403e560 |
| 5 | [#578](https://github.com/Xiao-John/XylophoneOS/pull/578) | 9bb748cb5ece0f944474187b439fa9ee99f7c0b1 |
| 6 | [#579](https://github.com/Xiao-John/XylophoneOS/pull/579) | 4709656477433c94f98e38af3d7b830505b206fb |
| 7 | [#584](https://github.com/Xiao-John/XylophoneOS/pull/584) | 1d7ecd6543f8b1fb2d3be14c937ca2e4a520d940 |
| 8 | [#586](https://github.com/Xiao-John/XylophoneOS/pull/586) | a1b97260caa747fcf571e3e47ef1344c36345b8f |
| 9 | [#583](https://github.com/Xiao-John/XylophoneOS/pull/583) | 1cdd329387fc6f80ef7b67237adf7a23d91edd31 |
| 10 | [#590](https://github.com/Xiao-John/XylophoneOS/pull/590) | 2e2701e93ac8d37f2c53ef36d4e493eab3e47974 |
| 11 | [#593](https://github.com/Xiao-John/XylophoneOS/pull/593) | 8ffb18f30772ce5165390cbf9721c1072308b289 |
| 12 | [#558](https://github.com/Xiao-John/XylophoneOS/pull/558) | cbb2ebffc6aae813ed0fcf9d813d3ea943e03a7f |
| 13 | [#570](https://github.com/Xiao-John/XylophoneOS/pull/570) | f8f7ff4a52e4bf21c6264e05c2dee4ac1ad8d085 |
| 14 | [#575](https://github.com/Xiao-John/XylophoneOS/pull/575) | c66627e196fcbb45ac28fcace7181c6c99de8f01 |
| 15 | [#567](https://github.com/Xiao-John/XylophoneOS/pull/567) | 36d603d520895b7915fccf41ba281267a9ead185 |
| 16 | [#573](https://github.com/Xiao-John/XylophoneOS/pull/573) | ad4260f10d08e6970c5a00ecfc6f84955cf5f3b1 |
| 17 | [#577](https://github.com/Xiao-John/XylophoneOS/pull/577) | c23bc962fc3c295c31949026a80994c501e9d5d0 |
| 18 | [#588](https://github.com/Xiao-John/XylophoneOS/pull/588) | c7476271b723cb1118583bec3dddf39f0e41c244 |

Merge commits preserve the original module ancestry. No branch was force-pushed.

## Reconciliation

- #574: retain both the main F11 execution-domain SDK section and Net2 revision 3,
  in the same order as the tested F28 composition.
- #578: current main had exactly the same tree as the module's composition base
  e788dc8f79dae3f426c1404ab1a8a2bcf8660812. Join the ancestry while retaining the
  module's existing tree 2ceea53e97ab237ecf09b9ef186a02b9f430bd1b byte for byte.
- #577: retain the allocated F11 ABI record and current Net2 records, then append
  the PCM record. The merged supervisor and SDK builder match their tested
  F29 composition 42d8a0f73f1bcd002d2e5ab7d95ce58b2dfb2ace byte for byte.

The integration adds no new runtime behavior. The final documentation PR updates
state.md once as the merger and records this handoff.

## Verification and evidence boundary

Before merging, completed CI checks on the eighteen original heads were successful;
CodeRabbit reported skipped and there were no submitted reviews. GitHub merge
results and a final GET of each PR confirm all eighteen merged into main.
Resolved documentation diffs were checked for whitespace errors. Existing frozen
serial logs with CRLF were preserved unchanged.

No new SDK/image build, guest run, broad regression suite, or long-duration
qualification was performed for this integration. The four F28 native guest cases
and eight F29 graphics/build/PCM guest cases retain their original source, SDK and
image bindings. They are separate qualification images, not a newly tested release.

- [F28 source-bound result and limitations](fad56d07_f28_source_bound_multi_tree_and_link_recovery_gu.md)
- [F29 graphics, native compiler and PCM result](9a7ac1a9_f29_shared_graphics_guest_qualification.md)

## Remaining work outside F24–F27

The formal roadmap still requires F10 input/capacity convergence, F12–F18 Linux
application loading, process/object semantics, desktop/application integration and
reference-profile/audio qualification, plus F30 modern boot/install/recovery and
F31 whole-system pressure, rebuilding in XOS and booting the new result.

F20–F23 already have implemented mechanisms and scoped guest results. Their
remaining reference-profile and larger-consumer combinations must be reported
separately rather than resetting the whole stages to unimplemented.

F28/F29 meet their declared scoped exit conditions. General IPv6 configuration,
server sockets, more audio formats and capture are further capability extensions.
PCM tree-level admission fairness is a source-level follow-up inference, not a new
reproduced failure; the existing run's recorded underruns leave sustained playback
quality and latency qualification open.

[Foundation roadmap](../plans/foundation_expansion.md) ·
[MWH requirements](../plans/mwh_initial_design.md) ·
[Network profile](../contracts/net_service_v2.md) ·
[PCM profile](../contracts/pcm_service_v1.md)
