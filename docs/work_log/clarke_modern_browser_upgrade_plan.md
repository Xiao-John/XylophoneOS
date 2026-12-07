# ClarkE modern browser upgrade plan publication

2026-12-07. Published the staged upgrade plan in `docs/plans/clarke_modern_browser_upgrade.md`.

The plan preserves the selected WebKit/WPE 2.54.2 source lock, GCC 16.2.0 static target SDK, Qt 6.8.3/QPA and CPU Skia. It distinguishes existing liteHTML/local/controlled-network evidence from actual WebCore qualification. Delivery is split into independently reviewable PRs: WebCore build closure, local page runtime, CSS/layout/media, Qt viewport, JSC/DOM, asynchronous navigation, NetworkProcess, WebKit2 process separation, hardening, browser UX and final integration.

Initial execution priority is full WebCore archive completion, then a real WebCore local-page guest, Qt viewport/input, and script-driven DOM mutation. Networking and process separation follow those gates. No production code or browser capability is changed by this planning PR.
