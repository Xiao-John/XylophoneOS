# File UI Migration Handoff

## Purpose

This document describes the current File application prototype and the integration points for moving its UI into the XylophoneOS desktop. The implementation is a pure Qt Widgets child window. It is intentionally backed by JSON sample data; it does not enumerate, modify, or launch files from the host operating system.

The implementation lives in `filewindow.h/.cpp`, the sample data lives in `basicconfig.json` under `filemanager`, and the SVG artwork lives in `icon/filemanager/`. `Background` owns the File window, routes Dock activation to it, and shares `WindowEdge` lifecycle behavior with Example Window. CMake refreshes the configuration, wallpaper, and icon folders beside the executable on every build.

## Configuration example

The following small configuration is valid for the File UI. `directories` contains every directory the address bar or sidebar can navigate to. A directory that has no entries still needs an empty array.

```json
{
  "filemanager": {
    "initialPath": "/recommend",
    "showExtensions": true,
    "locations": [
      { "name": "Recommend", "icon": "recommend", "path": "/recommend" },
      { "name": "Image", "icon": "image", "path": "/image" },
      { "name": "Video", "icon": "video", "path": "/video" },
      { "name": "Document", "icon": "document", "path": "/document" },
      { "name": "Disk1", "icon": "disk", "path": "/disk1", "storage": true }
    ],
    "directories": {
      "/recommend": [
        {
          "id": "folder-projects",
          "name": "Projects",
          "path": "/recommend/Projects",
          "type": "folder",
          "size": 0,
          "modified": "2026-11-10T09:30:00"
        },
        {
          "id": "file-readme",
          "name": "Readme.txt",
          "path": "/recommend/Readme.txt",
          "type": "file",
          "size": 2048,
          "modified": "2026-11-09T16:45:00",
          "thumbnailSource": "provider://readme-preview"
        }
      ],
      "/recommend/Projects": [],
      "/image": [],
      "/video": [],
      "/document": [],
      "/disk1": []
    }
  }
}
```

This is a `filemanager` section, not a replacement for the complete `basicconfig.json`. Keep the sibling `background` and `docker` sections when editing the application configuration.

### Configuration fields

| Field | Type | Meaning |
| --- | --- | --- |
| `initialPath` | string | Virtual directory selected when File is constructed. It must match a key in `directories`; the UI falls back to `/recommend` if it is missing. |
| `showExtensions` | boolean | Initial filename display preference. Defaults to `true` if omitted. Changes made in the options menu currently last only for the lifetime of the File window. |
| `locations` | array | Sidebar rows in display order. Each row has a display `name`, an icon basename, and a virtual `path`. |
| `locations[].storage` | boolean | Marks a storage entry. The sidebar inserts its Storage heading and the disabled Custom placeholder before this row. |
| `directories` | object | Maps normalized virtual directory paths to arrays of entry objects. This object is the complete prototype filesystem. |

| Entry field | Type | Meaning |
| --- | --- | --- |
| `id` | string | Stable, globally unique identity used for selection restoration and thumbnail caching. Keep it stable when the same item is refreshed. |
| `name` | string | Complete filename or folder display name, including extension when present. Search, sorting, tooltips, and activation use this value. |
| `path` | string | Destination virtual path for a folder or the virtual file path for a file. |
| `type` | string | `folder` or `file`. A folder path must have a corresponding key in `directories`. |
| `size` | number | File size in bytes. Folders conventionally use zero in the sample data. |
| `modified` | string | ISO 8601 modification time. Use a consistent timezone representation to keep lexicographic time sorting meaningful. |
| `thumbnail` | string | Optional local image path, resolved relative to the directory containing the selected JSON configuration. This is suitable only for the current static prototype. |
| `thumbnailSource` | string | Optional opaque provider key. It is passed through to `thumbnailRequested`; it is never interpreted as a command or launched by the File UI. |

Virtual paths use forward slashes and are looked up as JSON object keys after `QDir::cleanPath`. Do not mix path spellings such as `/disk1/Projects` and `/disk1//Projects`. Keep IDs unique across all directory arrays, including folders. JSON does not support comments, so keep explanations in this handoff document.

### Icon files

Sidebar `icon` values are basenames. For example, `"icon": "image"` loads `icon/filemanager/image.svg`. The current set is `folder`, `file`, `recommend`, `image`, `video`, `document`, `disk`, `custom`, `search`, `back`, `forward`, and `options`. Add a new SVG in that folder and use its basename in configuration. The folder SVG uses two paths: a continuous cyan body and a blue rounded tab over its upper-left edge.

Dock icons are configured separately under `docker.icon`; File's Dock entry uses the existing `./icon/file.svg`. The File window's sidebar category icon does not change Dock artwork.

## Existing behavior

- `Background` owns one `FileWindow` and adds its lifecycle state to the Dock's `file` marker.
- Clicking the Dock File entry opens, restores, or minimizes the same window. The window supports maximize/restore and left, right, and bottom resizing through `WindowEdge`.
- Sidebar selection navigates immediately. Double-clicking a folder navigates to its `path`; double-clicking a file emits `fileActivated(id, path)`.
- The address bar accepts only configured directory keys. Invalid paths restore the current address. Back and Forward traverse the visited-directory list; a new navigation truncates the forward branch.
- Search filters the current directory by the complete name, without changing navigation history. Its animated display preference does not strip the extension from the search source.
- The options menu sorts by name ascending, modification time newest first, or size largest first. Ties fall back to case-insensitive name order. The menu also switches Icons/List and toggles extension display.
- Extension display affects captions only. The underlying entry name, path, search text, sort tie-break, tooltip, and activation payload retain the complete value.
- Clicking blank space in the file viewport or exposed File surface clears the current file selection. Clicking an item selects it; double click activates it.
- Configured `thumbnail` images load locally. Entries with `thumbnailSource` emit one deferred request per ID during the lifetime of the File window. There is no automatic provider, filesystem watcher, disk persistence, file operation, or external app launch yet.

## Thumbnail provider contract

`FileWindow` exposes:

```cpp
signals:
    void thumbnailRequested(const QString &entryId, const QString &source);
    void fileActivated(const QString &entryId, const QString &virtualPath);

public:
    void supplyThumbnail(const QString &entryId, const QPixmap &thumbnail);
```

Connect a provider as soon as the File window is created. The initial directory may schedule its thumbnail requests with `QTimer::singleShot(0, ...)`, so connect before control returns to the event loop. A provider can be a QObject owned by the shell or a service passed to the File application; the UI should not own decoding policy.

Example shell connection:

```cpp
connect(fileWindow, &FileWindow::thumbnailRequested,
        thumbnailProvider, &ThumbnailProvider::request);
connect(thumbnailProvider, &ThumbnailProvider::thumbnailReady,
        fileWindow, &FileWindow::supplyThumbnail,
        Qt::QueuedConnection);
connect(fileWindow, &FileWindow::fileActivated,
        applicationRouter, &ApplicationRouter::openFile);
```

Decode image/video previews outside the GUI thread. Emit `thumbnailReady` back to the GUI thread, as shown, before constructing/updating any Qt widget state. `supplyThumbnail` ignores unknown IDs, caches a non-null pixmap by entry ID, and rebuilds the current listing. Supplying a null pixmap removes the cached image; a configured local `thumbnail` may then load again on rebuild. The provider is responsible for retries, cancellation, stale-result suppression, memory limits, and invalidation after the source changes.

Because IDs may be reused accidentally across reloads, a production provider should associate requests with a generation token or source revision before delivering results. The current signal contains only `entryId` and `source`; add a request token if the directory model becomes asynchronous or IDs can be recycled while requests are in flight. Scale or crop policy can be implemented in the provider or in a future thumbnail model; the current UI presents the supplied pixmap through `QIcon` while preserving its aspect ratio.

## Migration boundary

Keep the current UI concerns in the Qt Widgets layer: selection, icon/list layout, navigation history, sorting presentation, menu animation, and window lifecycle. Replace JSON lookup with a model/service boundary rather than adding direct filesystem calls to `FileWindow::rebuild()`.

A practical migration sequence is:

1. Define a directory model whose entries expose stable ID, complete name, type, virtual/display path, size, modification time, and optional thumbnail source.
2. Implement a storage adapter that maps OS locations to virtual paths and owns enumeration, permissions, file identity, and file operations.
3. Replace the JSON-backed `m_directories` lookup with model queries while keeping the view roles stable. Load large directories asynchronously and report errors through a UI-facing model state.
4. Connect `fileActivated` to an application router. Resolve allowed file types and launch policy in that router; do not execute paths supplied by configuration or a thumbnail source string.
5. Implement a thumbnail provider with bounded worker concurrency, cancellation, cache eviction, and source revision checks, then deliver completed pixmaps on the GUI thread.
6. Move `showExtensions`, sort order, view mode, and sidebar locations into the desktop's settings service if preferences should survive restarts. The current checkbox changes only in-memory state.
7. Add localized labels and accessibility names when the UI is attached to the OS shell. Current labels and this handoff use English.

The current stable API boundary for opening a file is `(entryId, virtualPath)`. Prefer resolving that path through the storage adapter rather than treating it as a raw host path. This keeps UI navigation portable across mounted disks, virtual locations, remote providers, and permission-filtered views.

## Build and validation

Build `GUI-Desktop` with the repository's Qt 6 CMake kit. The `desktop-assets` target refreshes `basicconfig.json`, `background/`, and `icon/` beside the executable on every build. Keep these runtime folders with the executable and restart the application after changing an SVG because existing `QIcon` instances may cache decoded artwork.

The focused integration harness is under `tests/file-check`. It covers staged SVG freshness, sidebar sizing and highlight motion, blank-click clearing, toolbar clearance during expanded window controls, search open/close and reversal, extension display, navigation history, thumbnail delivery, sorting, view mode, options animation, and Dock lifecycle. The broader window harness is under `build/window-check` when configured locally.

For a migration change, verify at least: a path with spaces; a suffix-free filename; a multi-dot filename; hidden files such as `.profile`; an empty directory; a rejected path; thumbnail completion after navigating away; a stale thumbnail result after data refresh; and activation through a virtual path. The current prototype handles basic final-suffix hiding and path validation, but does not yet implement the asynchronous stale-result cases.
