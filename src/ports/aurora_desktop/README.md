# Mobius — G0/G1 userland prototype

One native full-screen Surface, optional Aurora library, no AI required to operate.
This is not a window manager or cross-process compositor. Midnight Current is the
user-selected refinement priority; Daybreak and accessibility modes remain usable.

## Build

Use the matching frozen Qt 6.8.3 Widgets/Core/Gui build and threading SDK described
in [E17](../../../docs/plans/qt_e17_implementation.md). Do not mix Qt archives or
SDK runtimes. These builders validate SDK hashes and record full commands/inputs.

The glibc C/C++ candidate has a separate Qt Widgets build and Mobius entry.
See the [glibc desktop and session reproduction](../../../docs/work_log/8f0020c4_mobius_glibc_widgets_guest.md).

### Build from a relocated Widgets kit

Use the verified Linux arm64 Qt host kit and the unified glibc SDK v2 profile.
The Widgets producer uses the shared QtBase source and configuration from the
[unified Quick build](../qt6/quick/unified_sdk.md), with `FEATURE_widgets=ON`
and `FEATURE_filedialog=OFF`. It installs its own Core, Gui and Widgets headers
and archives. Quick keeps the headers and archives from its Widgets-disabled
build. Both targets can share the QtBase source archive and host generators.

Run the first command with `--check-inputs` to verify the SDK profile,
cross-tools, source and generators without configuring Qt or creating output.
Use a fresh build directory on a Linux filesystem for the build itself.

```sh
python3 -B src/ports/qt6/quick/build_target.py \
  --component widgets --host-kit "$HOST_KIT" --sdk-build "$SDK" \
  --sdk-profile "$PROFILE" --output "$WIDGETS_BUILD" --jobs 2

python3 -B src/ports/aurora_desktop/glibc/widgets_kit.py \
  --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --qt-build "$WIDGETS_BUILD/qtbase_build" --qt-prefix "$WIDGETS_BUILD/target" \
  --qt-source "$WIDGETS_BUILD/qtbase_source" --host-qt "$HOST_KIT/host_qt" \
  --qtbase "$HOST_KIT/qtbase.tar.xz" --output "$WIDGETS_KIT" \
  --target-receipt "$WIDGETS_BUILD/target_receipt.json"
```

The v2 receiver requires the staged kit and its target receipt. The receipt
binds the effective Qt features, target tree, CMake cache, prepared source,
native generators, cross-tools and SDK profile. The earlier v1 kit format
continues to work with its original SDK and profile.

Move the kit to a new prefix on the matching Linux host architecture. The reported manifest digest is
supplied separately to the receiver. The receiver needs the same glibc SDK
profile, matching cross-tools, CMake, Ninja and the Mobius sources. Its build
binds both full widgets-kit trees and the exact application link inputs.

```sh
python3 -B src/ports/aurora_desktop/glibc/build.py \
  --sdk-build "$SDK" --sdk-profile "$PROFILE" --widgets-kit "$MOVED_KIT" \
  --widgets-kit-sha256 "$KIT_MANIFEST_SHA256" --output "$MOBIUS_BUILD"
python3 -B scripts/package_desktop_products.py mobius "$MOBIUS_BUILD/mobius.elf" \
  --session "$MOBIUS_BUILD/mobius_session.elf" --sdk "$SDK" --profile "$PROFILE" \
  --revision "$REVISION" --output "$MOBIUS_XPK"
```

### Run the resident Dock with installed applications

Use `--resident-shell` with the Widgets kit and `--shell-python` pointing to
the matching PySide6 interpreter. The build includes Notes, Qt Demo and the
resident controller. Package the four ELFs as shown below. Click a Dock icon
to launch or switch windows. Right-click for window controls. Click the
desktop and press Ctrl+Q to sign out.

To authorize an external application, pass `--catalog-package PATH` for each
reviewed XPK at build time. Up to 16 releases can be selected. Install the
corresponding package on the work disk with xypm. Open the leftmost Dock icon
to refresh installed applications. See the [declaration](../../../docs/contracts/mobius_installed_apps.md)
and [two-release Palette example](../../../docs/reports/mobius_installed_apps_1227/README.md).

### Start the MU1 resident desktop preview

Pass any installed pilot app images to the glibc builder above with
`--mu1-notes PATH`, `--mu1-clarke PATH`, `--mu1-studio PATH` or `--mu1-demo PATH`.
The controller binds the built desktop and selected app images by SHA-256 and
size. Install the exact ELF at its guest path before launching it.

| Desktop choice | Stable ID | Guest executable |
|---|---|---|
| Notes | `xos.notes` | `/usr/bin/notes.elf` |
| ClarkE | `xos.clarke` | `/usr/bin/clarke.elf` |
| Studio | `xos.studio` | `/bin/studio.elf` |
| Qt demo | `friends.qt_demo` | `/usr/bin/qt_demo.elf` |

For Preview 4, start with the published glibc SDK and profile. Follow the
[Linux x86-64 Widgets producer](../qt6/quick/unified_sdk.md) to prepare
`HOST_QT` and build `WIDGETS_BUILD`. Stage that build with the same host
prefix and QtBase archive. Use the reported manifest SHA-256 as
`KIT_MANIFEST_SHA256`. Set `MOVED_KIT` to the verified kit directory on
the receiving Linux host.

```sh
python3 -B src/ports/aurora_desktop/glibc/widgets_kit.py \
  --sdk-build "$SDK" --sdk-profile "$PROFILE" --target-receipt "$WIDGETS_BUILD/target_receipt.json" \
  --qt-build "$WIDGETS_BUILD/qtbase_build" --qt-prefix "$WIDGETS_BUILD/target" \
  --qt-source "$WIDGETS_BUILD/qtbase_source" --host-qt "$HOST_QT" \
  --qtbase "$QTBASE_ARCHIVE" --output "$WIDGETS_KIT"
```

Build in a fresh directory. The receiver links Mobius, windowed Notes and
the independent Aurora example, then embeds their sizes and digests into
the session controller. Package all four executables in the build environment.

```sh
python3 -B src/ports/aurora_desktop/glibc/build.py --build-mu1-apps \
  --sdk-build "$SDK" --sdk-profile "$PROFILE" --widgets-kit "$MOVED_KIT" \
  --widgets-kit-sha256 "$KIT_MANIFEST_SHA256" --output "$MOBIUS_BUILD" --jobs 4
python3 -B scripts/package_desktop_products.py mobius "$MOBIUS_BUILD/mobius.elf" \
  --session "$MOBIUS_BUILD/mobius_session.elf" --sdk "$SDK" --profile "$PROFILE" \
  --output "$MOBIUS_XPK"
python3 -B scripts/package_desktop_products.py notes "$MOBIUS_BUILD/notes.elf" \
  --sdk "$SDK" --profile "$PROFILE" --output "$NOTES_XPK"
python3 -B scripts/package_desktop_products.py qt_demo "$MOBIUS_BUILD/qt_demo.elf" \
  --sdk "$SDK" --profile "$PROFILE" --output "$DEMO_XPK"
python3 -B tests/mobius_mu1_product_disk.py --profile "$PROFILE" \
  --kit-manifest "$MOVED_KIT/manifest.json" --build "$MOBIUS_BUILD" \
  --mobius "$MOBIUS_XPK" --notes "$NOTES_XPK" --demo "$DEMO_XPK" --output "$DISK_OUTPUT"
```

The resulting 512 MiB FAT32 image contains all three installed XPKs.
With Interactium running, enter this command in xsh:

```sh
interactium-session /usr/bin/mobius-session.elf --mu1
```

Apps open as children of the resident controller. The three app slots share
64 launch-history records per session. An unconfigured app reports unavailable.
Use the same xsh command without `--mu1` for the original single-app session.
To reproduce the two entry points, set `SYSTEM` to the extracted Preview 4
system containing its ISO and manifest. Use a fresh output directory per run.
The xsh test reads the installed disk and records the application process
identities, window contents, exit notifications and resources after logout.

```sh
run_xsh() {
  python3 -B tests/mobius_mu1_qt_guest.py --system "$SYSTEM" \
    --session "$MOBIUS_BUILD/mobius_session.elf" --desktop "$MOBIUS_BUILD/mobius.elf" \
    --notes "$MOBIUS_BUILD/notes.elf" --showcase "$MOBIUS_BUILD/qt_demo.elf" \
    --installed-disk "$DISK_OUTPUT/installed.img" --profile "$PROFILE" \
    --package "$MOBIUS_XPK" --notes-package "$NOTES_XPK" --showcase-package "$DEMO_XPK" "$@"
}
run_xsh --check-unsaved --output "$XSH_OUTPUT"
run_xsh --app-cycles 20 --output "$STRESS_OUTPUT"
run_xsh --hold-seconds 1800 --output "$HOLD_OUTPUT"
run_xsh --cold-samples 5 --output "$COLD_OUTPUT"
```

Build the authenticated Pumpkin image with the same controller. The guest test
copies the verified public FAT volume into a fresh installation, enrolls a
test account and drives the graphical session using QMP. It checks the
desktop's visible running list against the xsh reference and exercises login
after logout and after administrative revocation.

```sh
python3 -B scripts/build.py --output-dir "$PUMPKIN_SYSTEM" \
  --pumpkin-anchored-probe --pumpkin-native-login --pumpkin-user-login \
  --pumpkin-mu1-session-elf "$MOBIUS_BUILD/mobius_session.elf"
python3 -B tests/pumpkin_mu1_qt_guest.py --system "$PUMPKIN_SYSTEM" \
  --disk "$DISK_OUTPUT/installed.img" --profile "$PROFILE" --build "$MOBIUS_BUILD" \
  --mobius "$MOBIUS_XPK" --notes "$NOTES_XPK" --demo "$DEMO_XPK" \
  --xsh-report "$XSH_OUTPUT/first_round.json" --output "$PUMPKIN_OUTPUT"
```

See the [Preview 4 qualification log](../../../docs/work_log/0a6bbb5d_mobius_mu1_preview_4_product_qualification.md)
for the tested inputs and results.

The XPK uses the existing `xos.mobius` package and the public Mobius executable
and session paths. It carries the SDK and Qt notices, the QtBase source lock and
the generated Aurora wallpaper's provenance. The v2 package records the
product revision and a recipe digest with logical paths. The local ELF
receipts retain the full commands and actual input paths for verification and
relinking. Keep the source, SDK, kit, cross-tools and build options fixed when
comparing packages at the same revision.

The product materials capture
the actual static objects and archives used for both executables. Use the
original locked QtBase archive and the SDK and kit used by the receiver.

```sh
python3 -B src/ports/aurora_desktop/glibc/product_relink.py stage \
  --build "$MOBIUS_BUILD" --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --widgets-kit "$MOVED_KIT" --widgets-kit-sha256 "$KIT_MANIFEST_SHA256" \
  --qtbase "$LOCKED_QTBASE_ARCHIVE" --output "$MOBIUS_MATERIALS"
python3 -B src/ports/aurora_desktop/glibc/product_relink.py relink \
  --materials "$MOVED_MOBIUS_MATERIALS" --sha256 "$MATERIALS_MANIFEST_SHA256" \
  --output "$RELINK_RESULT"
```

The second command uses the matching target compiler, assembler and linker.
It verifies that both static ELFs reproduce the original receiver link byte
for byte.

To use a reviewed Qt archive, supply its directory and the externally checked
manifest digest to the `relink` command with `--replacement` and
`--replacement-sha256`. The directory holds `manifest.json` and a regular
static archive with the selected library's basename. Set the manifest's
`format_version` to `1`, `kind` to `mobius_qt_replacement`, and
`materials_manifest_sha256` to the original materials manifest digest. Set
`library` to its link-plan path such as `link/qt/lib/libQt6Gui.a`,
`original_archive_sha256` to its digest in the original materials, and
`archive_sha256` to the supplied archive's digest. The receipt records the
replacement identity and which ELF digests changed. Programs outside the
selected library's link plan are checked against their original digests.

The Curvive attribution and the public distribution record remain open.
[Acceptance plan](../../../docs/plans/mobius_unified_widgets.md)

### Earlier SDK build

```sh
python3 src/ports/aurora_desktop/build.py \
  --sdk "$SDK" --qt-build "$QT_BUILD" --qt-source "$QT_SOURCE" \
  --host-qt "$HOST_QT_683" --binutils "$TARGET_TOOLS" \
  --output build/aurora_desktop/target
python3 scripts/build.py --output-dir build/aurora_desktop/system
```

Outputs: `desktop/desktop.elf`, `studio/studio.elf`, `semantics/semantics.elf`,
`render/render.elf`, `session.elf`, `compositor_gap.elf` and hash receipts.
Notes uses `src/ports/qt6/build_widgets_fixture.py`; Browser has its own
`src/ports/aurora_browser/build.py`. Both must use these same Qt/SDK inputs.

Install the ELFs on a **dedicated test FAT disk** as `/usr/bin/mobius.elf`,
`/bin/session.elf`, `/bin/studio.elf`, `/bin/notes.elf`, `/usr/bin/clarke.elf` and copy
the public Browser fixtures into `/web/`. No host disk/partition is used.

Boot the generated image with that test disk using the existing QEMU runner.
At the serial console:

```text
run
interactium-start
interactium-session /bin/session.elf
```

`interactium-session` explicitly grants this non-GUI launcher the existing bounded
child-spawn authority and a private compositor-management pair. The launcher
registers each building GUI child's PID/image generation before it runs. GUI
children receive neither the management pair nor child-spawn authority. This
entry grants no MMIO/DMA/device access. App selection returns a bounded request
through normal exit status; the parent validates its whitelist, waits for the
desktop to release its Surface, launches the selected independent application,
waits and restores the desktop. No application-specific kernel operation exists.
Unprivileged startup without that explicit grant fails honestly.

Direct `interactium-run /usr/bin/mobius.elf` is a preview. It can exercise native settings
and controls, but app launch explains that a session parent is needed.
Settings are session/process local. A real live settings broker is not implemented.
Ordinary exec and Dash launches have no desktop admission and are explicit refusal
controls in the guest tests. See the [admission contract](../../../docs/contracts/desktop_admission.md).
Shell appearance is retained across child launches; legacy Notes/Browser still
use their existing E17 dark shells rather than claiming full G3 theme migration.

## Interaction

- Dock: Home, Apps, Studio, Settings, Quality, Hide. Hide affects the workspace
  panel, not a separate application window. Home restores it.
- Ctrl+, opens appearance; Ctrl+L opens the application launcher; Ctrl+D switches
  the two proposals; Escape returns Home, then exits; Ctrl+Q exits directly.
- Appearance: theme, high contrast, reduce transparency/motion and wallpaper.
- Quality: High/Balanced/Low/Safe or fully disable glass. Effective fallback is
  recorded separately when the cache cannot fit or generation exceeds its budget.
- Studio: real standard fields/editor/buttons, in-surface menu and notification.
  Native separate popup windows, global file dialogs and notifications await G2/G3.

The cursor and glass are owned by this application. They cannot read another
process's pixels. All timing/waits reuse existing Qt/XOS time domains.

## SSG / Intent probes

`notes.elf /synthetic-note.txt --ssg-probe` and `browser.elf --ssg-probe` explicitly
enable test-only serial scene export; Ctrl+I queries the scene. Normal launches
do not export it. Notes provides an initial bounded tree then document-role
queries; Browser queries its actual body text/link model and render fragments.
`semantics.elf` is the independent standard-Widgets provider and local grant
fixture. The deterministic mock consumer runs independently in the test harness;
it proposes data and cannot create a Grant. The fixture's explicit authorization
button tests local execution/verification only.

See the [SSG contract](../../../docs/contracts/semantic_scene_graph.md),
[G2 gap proposal](../../../docs/contracts/aurora_compositor_proposal.md),
[design/quality rules](../../../docs/design/aurora_glass_v2.md) and
[LP0 matrix](../../../docs/plans/localpilot_xos_lp0.md). Cross-process AI authority,
scene aggregation, real WebView/Tauri and LocalPilot operation remain unimplemented.

## Reproduce guest tests

```sh
python3 tests/aurora_desktop_guest.py --image "$IMAGE" --target "$TARGET" \
  --output build/aurora_desktop/interactive --case interactive
python3 tests/aurora_platform_guest.py --image "$IMAGE" --target "$TARGET" \
  --apps "$APPS" --output build/aurora_desktop/ssg --case semantic
```

Each output directory must be new. Runners verify ELF receipts, use synthetic
fixtures, actual QMP PS/2 events and QEMU scanout, and compare exact process
resources. The work log lists failures, actual qualified artifacts and remaining
gates. Existing system/Qt qualifications remain bound to their original inputs.
Public Qt binary distribution/member/license/relink qualification is not granted.
