# File manager requirements

Keep this file under 100 lines, including headings and blank lines. Update it as the user refines the design.
The [interactive mockup](file-manager.html) is the visual reference. It runs offline with simulated files, devices and actions.
The [architecture proposal](../design/architecture.md) covers implementation choices and benchmark details.

## Workflow and technology

- Build a native, keyboard-driven desktop file manager with [Blood](https://github.com/anomalyco/blood) for Linux, Windows and macOS.
- Read the Blood skill before editing Blood code. The current toolchain and search benchmark use Blood 0.0.23.
- Prefer `rg` over `grep` during development. The user permits subagents for independent pieces of work.
- Discuss major architecture and stack choices with the user first. Iterate on the interactive mockup before committing to the native UI.
- Minimize build and runtime dependencies. Avoid Qt 6. Keep search, rendering, previews, devices and file operations modular.
- Implement basic features in process with Blood, OS APIs or directly linked libraries. Never launch a shell or command-line tool to provide them.
- User-requested app launches are allowed. Pass paths as separate arguments to the executable without shell interpretation.
- Favor Blood. Use C for native code. No C++, CMake or Wine. Build with Make, Clang and Blood. Verify on KDE Wayland.
- Use SDL3 and SDL3_ttf for rendering and input. Keep reusable core, application logic, platform adapters, browsing, preview and UI separate.
- Keep tests focused. Support live config reload and one script flag for controlling the same actions used by the UI.
- Install a complete per-user config on first launch in the XDG config folder on Linux or Roaming AppData on Windows. Preserve existing files. Open it from the command palette or Ctrl+, in a text editor regardless of the JSON association.

## Performance

- Aim for instant builds, startup, first useful rows, navigation, scrolling, search and preview changes, even in huge directories.
- Show entries in batches. Draw visible rows and a small margin. Reuse icons and fetch metadata and thumbnails on demand.
- Keep enumeration, sorting, decoding and bulk I/O off the UI thread. Bound memory, cancel obsolete work and discard stale results.
- Measure clean and incremental builds separately. Measure first paint, first useful rows, input latency and full scan time separately.
- Test large directories with icons and previews enabled, rapid scrolling, slow USB devices and concurrent file operations.
- Proposed targets are under 1 s for a small incremental build, 100 ms for warm local rows and 16.7 ms for 95% of input-to-frame times.
- The [search benchmark](../design/search-bench/src/main.blood) ranks 50 results from 100,000 synthetic names in memory. It excludes disk and rendering.

## Visual design

- Keep the UI compact, elegant and focused on the list. Offer a consistent shared appearance and allow OS-specific adjustments.
- At rest each pane shows one quick navigation button left of its path and densely spaced rows. Indicate focus through the path and selection colors.
- Omit toolbar buttons for Back, Forward, Parent and Refresh. Omit split/preview buttons, overflow menus and persistent sidebars.
- Omit the column header row, permanent filter, status bar and item or selection counts. Keep navigation and sorting accessible by keyboard.
- Keep [25px of padding](reference/list-padding.png) on all four sides of each file list below its path. It stays fixed during scrolling.
- Use 16px JetBrains Mono Regular and SemiBold throughout the UI, including paths, filters, menus, palette, metadata and previews. Use a 10px character advance without ligatures. Preserve the bundled font license.
- Default to 28px rows. Keep the dark indigo background, blue selection, small file icons, 28px path bar and subdued metadata.
- Show names, sizes and modified dates by default. Let users choose columns, sorting and row density through the command palette.

## Panes and navigation

- Start with two side-by-side file panes. Support arbitrary horizontal and vertical splits, including three columns and a 2×2 grid.
- Allow resizing, docking, swapping, balancing and closing panes. Keep each pane's directory, history, filter, selection and scroll position independent.
- Drag a divider to resize or double-click to balance. Drag a path to another pane's center to swap or to an edge to dock.
- Click the full path to edit it. Support select all, copy, cut, paste, selection, Ctrl+Arrow word movement, Enter to navigate and Escape to cancel.
- Open a compact popup from each pane's button or Alt+P. Show configurable Places and live Devices with icons, usage bars and free space when available. Navigate only the invoking pane.
- Support parent, back, forward, home and refresh. Keep temporary search locations out of navigation history.
- Use a searchable command palette for configuration, advanced options, layout, columns, sorting, navigation, drives and devices.

## Fuzzy search

- Typing in a file list immediately filters that pane. Show the bottom filter only while its query is nonempty.
- Escape or erasing the last character hides the filter and restores the original location, selection and scroll position.
- Match only immediate entries of the search directory. Never recursively search descendants by default.
- Treat both `./` and `../` as one level up, `/` as root and `~` or `~/` as home. Resolve prefixes before matching the remaining name.
- Select the first row on initial load and the first match after filtering. Arrows change the selection.
- During filtering, Enter on a folder completes its name and appends a slash. Continue filtering there. Ctrl+Enter commits the current folder.
- Removing `/folder2/bla` from `folder1/folder2/bla` must return to the contents of `folder1`. Keep the query editable.
- Match cached names in process. No shell, subprocess or directory rescan per keystroke. All features must work without `fzf`, `rg` or `grep`.

## Context menus and file operations

- Follow the [menu reference](reference/context-menu.png). Keep menus small, align shortcuts on the right, use thin separators and an icon row.
- Resolve the exact click target before considering selection. Offer relevant actions for a file, folder, multiple items or the current directory.
- Padding, the side strip beside every row and space below the list always target the current folder, even when every row is occupied.
- Offer New Directory, Paste, Copy Path and current-folder shortcuts in empty space. Never target the neighboring file there.
- For entries, include Copy, Cut, Delete and Copy Path as appropriate. Folders can also offer Open.
- Read custom icon paths, executable paths, arguments and applicable targets from user configuration. Launch apps such as VS Code only on request.
- Support range selection, individual toggles, select all and bulk copy, cut, paste, move and delete across large nested trees.
- Keep jobs cancellable and report progress and failures. Avoid silent overwrites, copying a folder into itself and recursively following symlinks.
- Verify cross-device copies before removing sources. Prefer trash where available, confirm permanent deletion and test only on disposable fixtures.

## Previews and storage

- Start with preview hidden. Toggle it without losing the layout. Follow the focused selection and keep navigation responsive while decoding.
- Zoom a focused image around the pointer from 1% to 2000% with the wheel. Drag to pan and double-click to fit.
- Support images, playable video and broad previews including audio, text, code, PDFs, folders and archives. Provide a useful fallback for unknown files.
- Support multiple drives, USB keys and phones simultaneously. Handle connection, disconnection, locked devices and permission changes.
- Allow editing phone files through local copies and non-overwriting uploads where supported.
- Distinguish mounted paths from phone storage exposed through MTP or OS services. Offer only operations supported by the device.

## Mockup shortcuts

These are current prototype bindings. Keep them adaptable to each OS.

| Task | Keys |
| --- | --- |
| Commands and devices | Ctrl+Shift+P, F1 or right-click the path for commands. Alt+D for devices |
| Navigate | Ctrl+L edits the path. Backspace or Alt+Up goes up. Alt+Left/Right goes back/forward. F5 refreshes |
| Browse | Arrows, Home, End, Page Up/Down and Enter. Space toggles preview. Escape dismisses the current interaction |
| Focus and layouts | Tab or Shift+Tab cycles panes. Alt+1 through Alt+4 chooses one, two, three or four panes |
| Arrange | Alt+R splits right, Alt+B splits below, Alt+S swaps and Alt+W closes the focused pane |
| Select and act | Ctrl+A selects all. Shift extends and Ctrl toggles selection. Shift+F10 opens the context menu |
