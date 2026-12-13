# ClarkE modern browser upgrade plan

Status: execution plan; no browser capability is claimed by this document alone.
Baseline: main at `beea14caf027572b3c61fc4a50a9cc7764da9f48` (2026-12-07).

## Goal

Turn `xos.clarke` from a constrained local/controlled-network HTML viewer into a maintainable general-purpose browser built on the locked WebKit engine. Target modern-browser fundamentals: broad HTML5 parsing, CSS layout/painting, JavaScript/DOM integration, images and fonts, asynchronous navigation, HTTPS with real trust and DNS, multi-process isolation, and safe failure/recovery.

This is a staged compatibility target, not a promise of 100% web compatibility. Every capability is recorded as pass/partial/fail/not_run against a reproducible guest and source/SDK identity.

## Preserve and extend

- Keep the selected WebKit/WPE 2.54.2 source lock, XOS-specific patch queue, GCC 16.2.0, binutils 2.47 and static glibc C/C++ SDK. Re-evaluate upstream only through an explicit source-lock update PR.
- Keep Qt 6.8.3/QPA as the browser chrome and viewport integration layer.
- Keep CPU Skia as the first renderer. No GL/Vulkan/GPU assumptions are introduced.
- Preserve liteHTML local-page, native HTTP, controlled HTTPS, Skia raster and installed-package tests as legacy controls. Do not relabel them as WebKit qualification.
- Keep network and device policy in existing user services. No browser-specific kernel protocol or app-name privilege.
- Keep JIT disabled initially. A future JIT proposal must independently justify W^X executable-page authorization and security review.
- Keep audio/video codecs, DRM, extension marketplace and full cross-platform synchronization outside this phase.

## Target architecture

1. Browser UI task: Qt chrome, address entry, tabs, history, bookmarks, downloads policy and accessibility/input routing.
2. WebKit UIProcess: page/session lifecycle, navigation policy, process supervision and user-visible failure states.
3. WebProcess: WebCore, JSC interpreter, DOM, CSS, layout, fonts, images and software raster; no NIC, block, display or spawn device rights.
4. NetworkProcess: WebKit resource loading/cache and request scheduling; all sockets are obtained from the authenticated Net2 service.
5. Existing XOS services: DNS, TCP, TLS, trust roots, time/entropy, files and display remain authoritative. Cross-process buffers use existing IPC/grant/shared-memory ownership and revocation contracts.

## Delivery waves and PR boundaries

Each row is an independent module and a separate PR. Independent rows may be developed in parallel, but integration and merges follow the dependency order below. Submit each PR immediately after its module-specific acceptance; do not wait for the entire wave.

| Order | Module / PR scope | Dependencies | Exit evidence |
|---|---|---|---|
| 0 | This plan and baseline inventory | none | Source locks, existing artifacts and capability boundaries recorded |
| 1 | WebCore reproducible build closure | JSC/WTF, ICU, Skia, fonts, codecs | Full static WebCore archive and all generated inputs bound to lock/SDK |
| 2 | WebCore local-page runtime | 1 | Real WebCore parses and builds DOM for bounded local HTML; no fake parser |
| 3 | CSS/layout and image/font integration | 2 | CSS cascade, box/flex layout, text shaping, PNG/JPEG/WebP decode and deterministic pixel guest |
| 4 | Qt viewport and input bridge | 2,3 | Real WebCore page painted into Qt viewport; resize, scroll, pointer, keyboard and focus |
| 5 | JSC/DOM/browser binding | 2 | Script execution mutates DOM and styles; timers/events/microtasks and lifecycle are tested |
| 6 | Async navigation and cancellation | 4,5, Net2 | GUI stays responsive; redirect/abort/deadline/service death preserve prior committed page and release resources |
| 7 | NetworkProcess backend | 6, Net2/N4, TLS | WebKit NetworkProcess performs actual HTTP(S) through Net2; DNS and trust are service-backed |
| 8 | WebKit2 process separation | 4–7, spawn/IPC/shared-memory contracts | UIProcess/WebProcess/NetworkProcess are distinct tasks; WebProcess has zero device rights |
| 9 | Security and resource hardening | 7,8 | Origin policy, storage partitioning, permissions, download policy, hostile content limits, crash/reap and cancellation |
| 10 | Browser UX and web compatibility | 4–9 | Tabs/history/session restore policy, find-in-page, zoom, downloads, keyboard/accessibility, versioned compatibility report |
| 11 | Final integration and release gate | all | Same-source clean build, ordinary guest, controlled web suite, security negatives, resource recovery and license audit |

## Engineering rules

- One branch and one PR per module. Separate code from coordination docs when practical.
- At most three active worktrees, including coordination; no concurrent writes to shared `build/`. Build outputs remain external to source worktrees.
- No broad regression reruns for documentation-only or isolated changes. Run the narrowest production-linked host/guest checks that exercise the changed boundary.
- A build is not a guest run; a parser probe is not a page; a single WebProcess is not a WebKit2 isolation result; controlled HTTPS is not public trust.
- Record failures and unrun checks. Do not change acceptance thresholds after observing results.
- Public ABI, kernel interfaces, global state and shared build/profile changes are coordinated by the integrator. Do not introduce a new kernel browser ABI.
- Preserve license notices for WebKit, ICU, Skia, image codecs, fonts, TLS and all transitive static inputs.

## First execution priorities

1. Preserve the completed WebCore archive result: 2,205-member, 382,134,964-byte `libWebCore.a` built with GCC 16.2.0 from the locked software source. Do not spend another full build on the same inputs.
2. Resolve the actual local-page static-link frontier. The [full archive attempt](../reports/clarke_webcore_full_archive_20261127/archive.json) observed at least 110 unresolved symbols before the linker ran out of memory. The [two partial links](../reports/clarke_webcore_software_context_20261127/page_link_frontier.json) used 13 and 25 loose objects with the same 23 archives. Both omitted libWebCore and libPAL and used different JSC, WTF and bmalloc builds. Their 2,197 and 2,266 unresolved symbols describe only those subsets. Use the [page linker](../../src/ports/webkit/page/README.md#本地整页研究) to identify current references and definitions on a complete graph. Prefer compiling the missing real WebCore/PAL/WTF platform units or correcting archive/link ordering over stubbing engine behavior.
3. Link and run the existing `tests/fixtures/webkit/local_page.cpp` guest against the real WebCore archive. Prove DOM, computed-style geometry, layout and page pixels; the guest currently remains `not_run`.
4. Integrate the real page into the Qt viewport with input, resize and scrolling.
5. Bind JSC to the actual DOM and validate script-driven mutation, events and microtasks.
6. Only then make navigation asynchronous and connect the NetworkProcess.
7. Add WebKit2 process separation and adversarial isolation checks after the single-process WebCore page is stable.

## Current baseline and known gaps

- JSC interpreter and Test262 subset run in guest; JIT remains disabled.
- ICU 79.1 target archives, FreeType/HarfBuzz, Fontconfig, libxml2 and CPU Skia have XOS build/guest evidence.
- WebCore CMake software target exists and selected generated bindings, DOM/parser/layout/graphics translation units compile. The locked software archive was built successfully. The final page link and local page guest remain open.
- liteHTML supports a deliberately restricted HTML/CSS subset and synchronous, bounded networking; it remains a compatibility control only.
- Controlled HTTPS uses a developer CA/profile and explicit origin binding. Public DNS, production trust roots, asynchronous WebKit resource loading and NetworkProcess integration remain open.
- WebKit2 process separation and renderer zero-device-rights proof remain open.
- Modern features such as service workers, WebAssembly, WebGL/WebGPU, JIT, media playback, extensions and broad storage APIs are not in the initial acceptance target; each requires a separate capability and security decision.

## Completion definition

ClarkE is considered to have reached the initial modern-browser target only when a real WebKit page (not liteHTML) can load a representative local and controlled HTTPS site, execute script and mutate DOM, apply CSS layout, render text and common image formats in the Qt viewport, navigate asynchronously with cancellation, and do so with WebKit2 process separation and enforceable XOS service permissions. The report must list each web-platform feature as pass/partial/fail/not_run and must include resource recovery and hostile-input negatives.
