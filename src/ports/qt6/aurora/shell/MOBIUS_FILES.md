# Mobius file workspace

## Migration boundary

`FileWindow` is ported from GUI-Desktop under `FILE_MIGRATION_HANDOFF.md` (the source's actual handoff filename). The imported handoff and FILE_UI document describe the original JSON prototype. `file-migration-provenance.json` records upstream input hashes.

The port preserves the custom sidebar/delegates, icons/list options, suffix display, history, animated search/options, and WindowEdge chrome. It replaces `basicconfig.json` directory lookup with the shared `FileStore` service. File and Desktop resolve the same stable identities. File artwork is rasterized at build time because target Qt lacks QtSvg. The asset generator uses full resource paths for output names to avoid collisions between Dock and File's `file.svg`.

## Work disk and user namespace

On XOS, FileStore uses the existing POSIX/Qt filesystem adapter backed by the XOS file service and FatFs. The **System disk** sidebar entry opens /, the root of the attached QEMU work disk. The kernel currently exposes one work volume, not a multi-disk mount registry. This is a filesystem browser, not a partition editor or formatter. It never exposes Windows host drives.

On first use, the Developer home under the guest Users directory is created on that volume with Desktop, Applications, Documents, Videos, Pictures, and Downloads. Welcome.txt is seeded only when the user namespace is first created. These are real disk directories/files and survive restarting QEMU. Applications remains a reserved software directory and is hidden from directory listings and the sidebar. Quick Access contains Home, Desktop, Documents, Pictures, Videos, and Downloads. System disk appears under the separate Storage heading. Desktop and Downloads use monochrome SVG artwork matching Pictures and Videos; the build converts these vectors to target-compatible pixels.

The host preview defaults to the in-memory provider for safe design testing. Tests explicitly construct FileStore with a temporary directory as the disk root. Virtual absolute paths translate under that root; dot components, oversized paths and symlink traversal are rejected. XOS uses / as its disk root.

Enumeration is lazy per directory. A two-second poll checks directories already viewed and notifies views only if their metadata changes, including changes from another process. Disk IDs encode canonical paths; moves change them. They are live references, not immutable content snapshots. Offers validate current existence, path, size and modification metadata; same-size in-place changes within timestamp resolution are not detected. The mock provider retains stable IDs and strict global revision checks.

Text read/save is limited to 1 MiB. XOS saves use staged replacement, sync and byte verification. Copies stream bytes with limits of 64 MiB per operation, 4096 entries and 32 directory levels. Batches are preflighted for collisions, reserved user folders and nested/self-descendant moves. Failure attempts to undo created destinations or completed renames. This is not a crash-atomic multi-file transaction; I/O or rollback failures require inspecting the volume. File performs no formatting or raw block writes.

Enumeration and transfers currently run on the GUI thread. Asynchronous I/O, capacity/health reporting, multiple mounts, hotplug, permissions and trash remain future work. Desktop icon positions still last only for the current session.

## Interaction

- Dock File opens the browser. `+` opens another File window.
- Sidebar or double-clicked folders navigate; the address bar rejects unavailable paths.
- Drag from blank file space to select a rectangle of files. Release and metadata/thumbnail refresh preserve every selected item; pressing an already selected item keeps the batch intact for dragging. Ctrl/Shift adds a rectangle to the selection. A click on an already selected item without dragging selects that item alone.
- Desktop is an interactive transparent layer above wallpaper and below application windows, Dock, and Status. Drag icons to place them freely; positions survive model refresh within the session.
- Drag between File views or between File and Desktop to move. Hold Ctrl for a copy. Drop on a folder to target that folder; drop on blank space to target the current directory. Batch transfers reject collisions, invalid identities, nested selections, and moving a directory into itself, before modifying the tree. The six user folders are reserved roots.
- Escape cancels an active drag. Source mouse state is reset before model mutation.
- `.txt` opens Notes. Other files show an application chooser. Configuration never executes arbitrary filenames or command strings.
- Drop a file onto the Notes editor to open its content without moving the source. The attachment row below Save can be dragged back to File/Desktop. Save updates the opened file; a new note is saved as `Documents/Note N.txt`.
- Right-click a file, folder, blank directory, Desktop, or application to show its configured menu. Notes exposes a New Note command.

## File transfer protocol v1

MIME: `application/vnd.mobius.file-offer+json`.

```json
{"version":1,"provider":"mobius.mock-user","revision":"1","items":[{"id":"mock-9","path":"/Shared/Welcome.txt"}]}
```

The offer contains references, never raw pointers or instructions. The receiving provider validates version/provider, a decimal-string revision, nonempty unique identities, and paths against current entries. Limits: 64 KiB and 128 items. For the mock provider, any intervening model mutation invalidates an outstanding offer. The disk provider validates the current per-item metadata instead of a process-local global revision. A storage destination chooses Move or Copy, validates the complete batch, commits atomically, then notifies views. Moving preserves IDs; copying gives the entire subtree new IDs. An application receiver resolves references to contents and does not imply source deletion.

FileDragBroker handles local pointer gestures and registers FileSurface destinations and application reference receivers. `registerReceiver(widget, callback)` takes a callback returning `bool`: true acknowledges a supported reference handoff; false rejects it. For example, Notes accepts exactly one regular file and rejects directories or a multi-file offer. The same validation/dispatch function handles local and cross-process offers. A rejection never removes the source. On XOS it calls the QPA bridge at the drag threshold. Interactium authenticates the source against its IPC session, window ownership and current left-button pointer grab.

Rebuild the compositor and Qt platform plugin together. Protocol v1 keeps upstream shared-buffer operations at 15–17 and assigns cursor shape to 24. File operations use 18–22 in this order: file_drag_begin, file_drag_cancel, file_drop_poll, file_drag_status and file_drop_complete. The IPC offer limit is 3072 bytes (the local decoder permits 64 KiB). The real provider ID is xos.work-disk. Interactium copies the offer and assigns a serial. On physical release it hit-tests the compositor stack and routes an offer only to a different owner's window. The source deletes nothing; a File destination performs its validated move/copy. The target polls once through its authenticated window session and acknowledges acceptance/rejection with the serial. Completion rejects replay, foreign windows and stale serials.

QPA posts the offer to the GUI thread. The broker resolves the widget at the global drop point and invokes its registered destination/receiver. Other apps must implement these wire operations or use this QPA/broker integration. Unregistered targets reject the drop. This is not a generic Qt QDrag backend; drag-enter/leave feedback, negotiated MIME/actions, a capability sandbox and arbitrary external providers are future work. Current processes already share the file service's volume access.

Escape, input resync, source/target destruction, hiding and disconnect cancel outstanding transfers. One transfer may be outstanding in the compositor. A stalled target can retain it until it disconnects; session timeout/recovery is future work.

The desktop window role keeps the shell below normal windows even when clicked. Before creating its native surface, the shell sets the explicit one-shot xosDesktopNextWindow application property. QPA consumes it and marks that QWindow xosDesktopSurface. Role selection does not depend on the executable name.

The ELF supports separate process test windows with `--file-peer` and `--notes-peer`. File displays Downloads as a FileSurface; drag files from Desktop to that process and back. Notes accepts a file reference on its editor, offers Save, and exposes the opened file in a draggable attachment row. Opening a file leaves it in its current directory. Dragging that attachment onto a storage surface moves it, or copies it while Ctrl is held. Participants use the shared work volume; no host filesystem drag or arbitrary unregistered application support is implied.

The QPA timestamps input when the worker receives it rather than after a slow GUI paint, and forwards right-button release as a Qt context-menu event.

The PS/2 queue coalesces trailing motion packets without discarding button or key transitions. Interactium recomposes damaged regions, including old and new cursor bounds, before blending the Mobius cursor. The Qt backend uses the upstream transactional tile protocol over named IPC; the old local batch buffer syscall is not used. Set XOS_QPA_TRACE=1 when building the Qt ELF to enable per-input and per-frame diagnostics (trace output affects timing).

## Context menu configuration

Edit `file-actions.json` and rebuild resources. On a host preview, `MOBIUS_FILE_ACTIONS` can point to an explicit replacement JSON file, read once at startup. `associations` maps suffixes to registered application IDs. `menus` keys include desktop, directory, folder, file, file:txt, and application:notes. Each menu entry contains label and action.

Built-in actions: open, open-with, new-folder, properties. A program sets the `mobiusContext` property on its client widget and calls `FileActions::registerMenuAction(scope, action, callback)` to register additional semantic commands. Unknown action IDs are omitted. Labels/configuration cannot run shell commands. Notes registers new-note. To add file handlers, register their allowed application IDs via `registerApplication`.

## Validation and launch

Host targets: aurora_shell_test and mobius_files_test. The latter covers provider batch rollback, copies of folder subtrees, identity stability, stale/invalid offers, actual pointer-driven transfers, drag cancellation, free icon positions, application handoff, navigation, live view refresh, Open With, context menus, and multiple File windows.

XOS build: `build/mobius_files_v3/MOBIUS_DESKTOP.ELF`. Prepared work disk: `build/mobius_files_v3/mobius-current.img`. Matching system ISO: `build/mobius_perf/system/xos-install.iso`.

```powershell
python scripts/run_qemu.py --iso-file --image build/mobius_perf/system/xos-install.iso --work-disk build/mobius_files_v3/mobius-current.img --vga
```

Serial console:

```text
run
demo quiet
interactium-start
interactium-run --background /MOBIUS_DESKTOP.ELF
interactium-run --background /MOBIUS_DESKTOP.ELF --file-peer
interactium-run --background /MOBIUS_DESKTOP.ELF --notes-peer
```

Guest test:

```powershell
python tests/mobius_disk_guest.py --iso build/mobius_perf/system/xos-install.iso --disk build/mobius_files_v3/mobius-current.img --output build/mobius_files_v3/guest
```

Host tests cover disk restart persistence, cross-provider offers, invalid batch preflight, path traversal rejection and subtree copy. tests/interactium_file_drag_test.cpp covers ownership, oversized offers, pointer grabs, duplicate delivery, completion replay, Escape/disconnect and desktop stacking.

Run the guest test on a fresh disk. It checks rejection by an unregistered target, then moves Welcome.txt to the peer Downloads view and back. A rejected or oversized native drag is canceled rather than falling through to widgets hidden beneath another process. The --verify-only option reboots the same disk for persistence inspection. Never import into a running disk.
