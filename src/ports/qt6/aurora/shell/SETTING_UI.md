# Setting window integration

`SettingWindow` inherits `WindowEdge` and shares `ShellNavigation::Sidebar` with File. Launch ID: `setting`. `Background` routes the desktop menu, Dock and application browser to one instance. The fixed Users entry shares a rounded navigation surface with the category list. It uses `icon/setting/avatar.svg` and spans two standard row heights. The other 13 categories scroll independently. Each section in `settingwindow.cpp` has a stable ID. Account control intentionally has no sections.

## Adapter boundary

- Connect `pageRequested(id)` to a read adapter. Requests repeat on navigation or filtering. Return display-safe plain text through `supplyStatus(id, summary)` on the GUI thread. Unknown IDs are ignored. An empty summary restores the built-in explanation. No provider is required to navigate. The initial page is constructed before external connections; supply initial summaries directly.
- `previewChanged(values)` publishes committed desktop changes immediately. Background uses it for wallpaper, clock and Dock behavior. Desktop icon sizes only affect the preview. Closing or minimizing retains saved choices.
- `preferencesSaved(values)` fires after local atomic commit. File defaults are applied at startup and commit. `preferences()` returns the last committed snapshot. These signals do not acknowledge a guest service write. Add request IDs, validation, error reporting and authoritative readback before enabling service-owned controls.
- Mobius owns desktop preferences. Interactium owns window policy. Network, packages, audio, environment and other service pages are read-only. Do not infer guest capabilities from the host Qt runtime.

## Local schema

`QStandardPaths::AppConfigLocation/preferences.json` is separate from the staged `basicconfig.json`. Version 1 stores `wallpaper` (Original/Mist/Ocean/Dusk or a local media object), `icons` (Small/Medium/Large), `sort` (Name/Size/Time), `date` (yyyy/M/d, dd/MM/yyyy, MM/dd/yyyy), and booleans `autoHide`, `showDate`, `weekday`, `hour24`, `seconds`, `list`, `extensions`. Original uses `background.image`; extensions default to `filemanager.showExtensions`. Missing or invalid fields use defaults. Unknown keys are ignored. Newer versions are read-only; add explicit migration before accepting another version. Each changed option commits immediately via QSaveFile. A failed write restores the previous selection without publishing a change. There is no footer or pending draft. Scroll edges fade only where more content remains.

Run `build/file-check/file-check.exe` from the project root after rebuilding the test target. Tests isolate the preferences directory from the desktop application.


## Background and selection controls

Use Personalization > Background to select a preset, picture or video. The back arrow restores the previous scroll position. SettingCombo uses the Qt combo box keyboard model with a rounded surface and popup. Wheel scrolling passes to the page. Each activation saves immediately.

`chooseBackground(path, video)` accepts a local file from the system picker or a future shell picker. The wallpaper field also accepts `{"type":"image","path":"..."}` or `{"type":"video","path":"..."}` with an absolute path. The file stays in place. A missing file on restart falls back to the configured wallpaper. Invalid selections leave the previous source active. The video player has no audio output and loops indefinitely. The first decoded frame commits the new source; later frames refresh the existing background layer and status contrast without writing preferences. A replacement or timeout discards the pending player. Special backgrounds remain unavailable until a provider owns the background layer.

Build with Qt Multimedia and deploy its media backend alongside Qt Widgets and SVG. The optional video regression fixture is `build/setting-test.mp4` (0.75 s, 12 fps, H.264). The test checks playback beyond one loop and verifies that switching to a preset stops frame delivery.

## Motion and hit areas

The Background button fills its rounded card, including the padding. Forward and back navigation slide the content pane in opposite directions over 250 ms (OutCubic). The sidebar uses a single 260 ms OutCubic selection rectangle spanning both Users and the category list. Dropdowns fade in over 190 ms and out over 150 ms; the chevron follows the same progress. A mouse-transparent snapshot finishes the exit after Qt releases the popup grab.
