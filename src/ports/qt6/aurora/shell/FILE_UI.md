# File UI prototype

File is a pure Qt Widgets browser hosted inside Background. Its virtual filesystem comes from the `filemanager` section of `basicconfig.json`; browsing never enumerates or modifies the host filesystem. Launch File from the Dock or application browser. Window launch, minimize, restore, maximize, edge resizing, running markers, and shell stacking reuse WindowEdge.

## Configuration

`initialPath` selects the first directory. `locations` provides sidebar records with `name`, SVG `icon` basename, virtual `path`, and optional `storage: true`. `directories` maps each absolute virtual path to an array of entries. Every folder destination must have an array, including empty folders.

An entry contains a globally unique `id`, display `name`, `type` (`folder` or `file`), absolute virtual `path`, numeric `size` in bytes, and `modified` in ISO 8601 format. Use consistent timestamps and time zones for chronological sorting. Optional `thumbnail` points to a local image relative to the configuration directory. Optional `thumbnailSource` is an opaque identifier for a future decoder, not a command or executable.

## Navigation and interaction

Single click selects a caption with a gray rounded background; list mode selects the row. Double click opens a folder or emits `fileActivated(id, virtualPath)`. No external process is launched. Address entry accepts only configured paths and restores the previous address on invalid input. Back and Forward traverse visited directories, appear disabled when unavailable, and discard forward history after a new destination. Search filters the current directory without changing history.

The options surface opens and closes with reversible OutCubic geometry animation. Clicking outside or pressing Escape dismisses it. Name sorts ascending without case sensitivity; Time sorts newest first; Size sorts largest first. Equal values fall back to name. Icons and List share selection, navigation, thumbnails, and sorting.

## Thumbnail integration

Connect `thumbnailRequested(entryId, source)` before the event loop runs. Requests are deferred and emitted once per ID during this window lifetime. Decode in a worker, then marshal the result to the GUI thread and call `supplyThumbnail(entryId, pixmap)`. Never construct or update UI widgets in a worker. Unknown IDs are ignored. A null pixmap removes the cached result; the configured local preview may then reload. The provider owns retries and can deliver later updates with the same ID. Thumbnails are cached by stable entry ID and preserve aspect ratio through QIcon painting. Without a preview, the generic SVG remains visible.

## Rendering and scaling

All assets under `icon/filemanager` are editable SVGs: folder, file, recommend, image, video, document, disk, search, back, forward, and options. The folder has a continuous blue body and a darker rounded tab. File-specific window controls and toolbar buttons both use 36 logical pixels at desktop height 768; desktop-height scaling changes them together. Controls retain expanding hover words. The toolbar reserves room for an expanded control. The browser enforces a usable minimum frame size. WindowEdge defaults retain the Example Window geometry.

## Validation

The integration harness in `tests/file-check` checks Dock launch/minimize/restore, configured navigation, unavailable history, invalid paths, history truncation, deferred thumbnail delivery, sorting, view changes, and popup animation. Configure it with CMake and Qt6 Widgets/Svg, then run `file-check` from the project root so the fallback configuration path resolves. `-platform offscreen` supports headless checks; the Windows platform is preferable for font and visual review. The harness saves `build/file-ui.png`.


## Compact sidebar and animated selection

Sidebar headings use 28 logical pixels and locations use 40 at desktop height 768. A custom delegate replaces native item padding. Its shared rounded selection rectangle moves with OutCubic easing over 260 ms, including rapid changes of direction. The disabled Custom placeholder is reserved for future user locations. File-caption selection also moves between entries with OutCubic easing over 240 ms.

Search opens over 280 ms and closes over 210 ms with OutCubic easing. Width, height, opacity and file-content offset move together; repeated toggles reverse from the current progress. Focus enters the field after opening completes. Rounded field painting stays live during the transition.

The desktop-assets CMake target copies configuration and artwork to the executable directory on every build, including builds with only SVG changes. Previously, configuration-time copies could leave an older folder icon beside the executable. Restart an already running application after a build to reload its cached artwork.


## Selection clearing and filename display

Clicking blank space in the file viewport or the exposed File window surface clears both selected entries and the current entry. Sidebar navigation and option controls preserve file selection until navigation replaces the directory. The toolbar starts farther left and reserves 300 logical pixels at the right for expanding window controls.

The options panel uses fixed row heights and top alignment, with an eight-pixel top inset at desktop height 768. Its height follows the content instead of stretching labels into spare space. `Show file extensions` defaults to the configuration's `filemanager.showExtensions` boolean (true when absent). Toggling it updates both Icons and List captions while preserving selection. Only the final suffix is hidden; folder names and suffix-free names stay intact. Sorting, filtering, tooltips, paths, thumbnail IDs and file activation continue to use the complete original name. This prototype stores changes for the current window lifetime only; it does not rewrite the configuration.
