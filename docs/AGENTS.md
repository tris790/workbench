# File manager requirements

Keep this file under 100 lines, including headings and blank lines. Update it as the user refines the design.
The [interactive mockup](file-manager.html) is the visual reference. It runs offline with simulated files, devices and actions.
The [architecture proposal](../assets/design/architecture.md) covers implementation choices and benchmark details.

## Workflow and technology

- Build a native, keyboard-driven desktop file manager with [Blood](https://github.com/anomalyco/blood) for Linux, Windows and macOS.
- Read the Blood skill before editing Blood code. The current toolchain and search benchmark use Blood 0.0.23.
- Prefer `rg` over `grep` during development. The user permits subagents for independent pieces of work.
- Discuss major architecture and stack choices with the user first. Iterate on the interactive mockup before committing to the native UI.
- Minimize build and runtime dependencies. Avoid Qt 6. Keep search, rendering, previews, devices and file operations modular.
- Implement basic features in process with Blood, OS APIs or directly linked libraries. Never launch a shell or command-line tool to provide them.
- User-requested app launches are allowed. Pass paths as separate arguments to the executable without shell interpretation. On Linux move each launched app into its own systemd scope so task managers never count its usage as Workbench.
- Favor Blood. Use C for native code. No C++, CMake or Wine. Build with Make, Clang and Blood. Verify on KDE Wayland.
- Use SDL3 and SDL3_ttf for rendering and input. Keep reusable core, application logic, platform adapters, browsing, preview and UI separate.
- Keep tests focused. Support live config reload and one script flag for controlling the same actions used by the UI.
- Support one-command source installs for Linux and Windows. Build for Windows inside WSL or Linux with `build-windows.sh` and never require build tools on Windows. Register Workbench with its icon in the application launcher or Start menu, create settings and remove recognized legacy registrations without deleting user data.
- Link source installs on Linux and Windows to the checkout so the terminal command and desktop launcher use the latest build without reinstalling. Keep portable archives independent. Support offline Windows install and updates from the bundled ZIP without WSL, MSYS2 or MinGW on the host.
- Install a complete per-user config on first launch in the XDG config folder on Linux or Roaming AppData on Windows. Preserve existing files. Open it from the command palette or Ctrl+, in a text editor regardless of the JSON association.

## Performance

- Aim for instant builds, startup, first useful rows, navigation, scrolling, search and preview changes, even in huge directories.
- Show entries in batches. Draw visible rows and a small margin. Reuse icons and fetch metadata and thumbnails on demand.
- Keep enumeration, sorting, decoding and bulk I/O off the UI thread. Bound memory, cancel obsolete work and discard stale results.
- Measure clean and incremental builds separately. Measure first paint, first useful rows, input latency and full scan time separately.
- Test large directories with icons and previews enabled, rapid scrolling, slow USB devices and concurrent file operations.
- Proposed targets are under 1 s for a small incremental build, 100 ms for warm local rows and 16.7 ms for 95% of input-to-frame times.
- The [search benchmark](../assets/design/search-bench/src/main.blood) ranks 50 results from 100,000 synthetic names in memory. It excludes disk and rendering.

## Visual design
- Use [Sky — Daylight](../assets/packaging/io.github.tris790.workbench2.svg) for the launcher. Keep the light blue backdrop behind the cat for visibility on dark panels. Refresh the KDE icon on reinstall and keep the Windows [icon](../assets/packaging/workbench.ico) in sync with the SVG.
- Keep the UI compact, elegant and focused on the list. Offer a consistent shared appearance and allow OS-specific adjustments.
- At rest each pane shows one quick navigation button left of its path and densely spaced rows. Indicate focus through the path and selection colors.
- Omit toolbar buttons for Back, Forward, Parent and Refresh. Omit split/preview buttons, overflow menus and persistent sidebars.
- Omit the column header row, permanent filter, status bar and item or selection counts. Keep navigation and sorting accessible by keyboard.
- Keep [25px of padding](reference/list-padding.png) on all four sides of each file list below its path. It stays fixed during scrolling.
- Use 16px JetBrains Mono Regular and SemiBold with a 10px grid and no discretionary ligatures. Preserve the bundled font license. Support UTF-8 throughout the app, including filenames, editing, search and previews. Keep graphemes intact, use system font fallback and preserve exact filesystem names.
- Default to 28px rows. Keep the dark indigo background, blue selection, small file icons, 28px path bar and subdued metadata.
- Show names, sizes and modified dates by default. Let users choose columns, sorting and row density through the command palette. Resting the pointer on an abbreviated name shows it in full in a small tooltip beside the row.

## Panes and navigation

- Default to two side-by-side file panes. Restore the normal window size from the layout configuration and center it at startup where supported. Debounce resize saves and flush on exit. Restore each pane's folder, falling back to home when unavailable, and the last split tree, ratios, focused pane and preview placement and visibility across restarts. Support arbitrary horizontal and vertical splits, including three columns and a 2×2 grid. Open panes added by a preset or split in the configured `start` folder, or in the focused pane's folder when unset, even when reusing a parked pane.
- Allow resizing, docking, swapping, balancing and closing panes. Keep each pane's directory, history, filter, selection and scroll position independent.
- Drag a divider to resize or double-click to balance. Drag a path or Alt-drag anywhere in a file pane or the preview without changing the selection.
- Lightly highlight the drop zone while dragging. Drop on another pane's center to swap or an edge to dock. Escape cancels.
- Highlight the hovered folder name in the path and show the same hand cursor as the quick navigation button. Click a name to navigate there, or click a slash or empty space to edit the full path. Support select all, copy, cut, paste, selection, Ctrl+Arrow word movement, Enter to navigate and Escape to cancel.
- Open a compact popup from each pane's button or Alt+P. Offer new canvas and Markdown tiles here and in the command palette. Show configurable Places and live Devices with total capacity centered beneath each device icon, usage bars and free space when available. Navigate only the invoking pane.
- Accept Windows UNC shares and mapped drives directly in the path bar without discovery. Integrate optional WSL distributions with Devices, refresh, file transfers, Explorer and context menus. Launch apps in the chosen environment with its path format. Support parent, back, forward, home and refresh. Keep temporary search locations out of navigation history.
- Use a searchable command palette for configuration, advanced options, layout, columns, sorting, navigation, drives and devices.

## Fuzzy search

- Typing in a file list immediately filters that pane. Show the bottom filter only while its query is nonempty.
- Escape hides the filter and commits the folder it reached, keeping the highlighted entry. Erasing the last character, or Escape when the filter never left the original folder or its folder cannot be read, restores the original location, selection and scroll position.
- Match only immediate entries of the search directory. Never recursively search descendants by default. Ctrl+F opens the same bottom bar in yellow with an added folder tree icon and fuzzy finds in all nested folders like fzf. Spaces separate terms that must all match. Show relative paths, best match first. Enter on a file goes to its folder and selects it. Keep it extremely fast without using excessive CPU or memory. Do no work until something is typed, and free the index on close.
- Treat both `./` and `../` as one level up, `/` as root and `~` or `~/` as home. Resolve prefixes before matching the remaining name.
- Select the first row on initial load and the first match after filtering. Arrows change the selection.
- During filtering, Enter on a folder completes its name and appends a slash. Continue filtering there. Ctrl+Enter commits the current folder.
- Removing `/folder2/bla` from `folder1/folder2/bla` must return to the contents of `folder1`. Keep the query editable.
- Match cached names in process. No shell, subprocess or directory rescan per keystroke. All features must work without `fzf`, `rg` or `grep`.

## Context menus and file operations

- Follow the [menu reference](reference/context-menu.png). Keep menus small, align shortcuts on the right, use thin separators and an icon row.
- Resolve the exact click target before considering selection. Offer relevant actions for a file, folder, multiple items or the current directory.
- Padding, the side strip beside every row and space below the list always target the current folder, even when every row is occupied.
- Offer New Directory (Ctrl+Shift+N), New File (Ctrl+N), Paste, Copy Path and current-folder shortcuts in empty space. Never target the neighboring file there.
- For entries, include Copy, Cut, Delete and Copy Path as appropriate. Folders can also offer Open.
- Prefill removable, editable quickActions in config.json with Terminal, Editor and one archive action. Editor opens the clicked file or folder, or the pane directory on empty space. Hide it for multiple selections by default. Let `editor` and `terminal` with their argument lists replace the defaults. On Windows default to VS Code, then Notepad, and open terminals as a tab in the most recent Windows Terminal window. In WSL panes open Windows Terminal in the matching distro and directory, and host VS Code with the WSL extension for a file or folder. Omit a separate Open in WSL command. Show Decompress for a single archive and Compress otherwise. Use gold 16px folder icons labeled ZIP and stacked UN/ZIP. Use installed terminal and editor icons with generic fallbacks. Never bundle third-party app icons.
- Read custom icon paths, executable paths, arguments and applicable targets from user configuration. Launch apps such as VS Code only on request.
- Double-click opens an entry only when both clicks hit it. Quick clicks on different entries only select. Support range selection, individual toggles, select all and bulk copy, cut, paste, move and delete across large nested trees. Drag files between panes and to or from other apps on Linux, Windows and macOS.
- Keep jobs cancellable and report failures. After two seconds show the running action and a progress bar. Animate it when the total is unknown. Avoid silent overwrites, copying a folder into itself and recursively following symlinks.
- Verify cross-device copies before removing sources. Prefer trash. On Linux, immediately delete without confirmation when GIO reports trash is unsupported. Confirm explicit permanent deletion (Shift+Delete) and the selection-independent Empty Trash palette action. Test only on disposable fixtures.

## Documents, previews and storage

- Open canvases with the pen active and omit the instruction banner. Omit toolbar buttons for pan, paste image, undo and redo but keep their shortcuts. Collapse the palette into one dot that shows the current color, white by default, and give the canvas background a matching square, transparent by default. Each opens a smoothly expanding menu of every color with a custom color picker. Stroke width and opacity show their current value and expand into the same kind of menu. Default to the third of four stroke widths. Remember the last chosen stroke width, color and background in the layout file and start new canvases with them. Opened boards keep their own background. Keep drawing tools active through repeated use, undo and redo. Keep subpixel pen input and smooth each stroke once on release, within a pixel of what was drawn, so it stays clean when zoomed. Show a live selection rectangle and support group edits. Offer a cut tool that closes a shape around clicked dots, previews and adjusts it, and splits images into two objects when the inside is dragged, cut or deleted, as one undoable step. Resize from any corner with the opposite corner fixed. Ctrl+A then Delete clears the canvas in one undoable step, even with Ctrl held. Support vector drawing, freehand, colors, text, pasted images, per-object opacity, editable boards and PNG export with the canvas background (dark when none is set) or a transparent one. Copying a selection offers editable objects to canvases and a PNG of only the selection to other apps, plus a standard bitmap on Windows. Typing on a selected rectangle or ellipse edits a centered label that moves and resizes with the shape. Double-clicking canvas text selects the full label. Let users color text independently with the palette while editing or by Shift-clicking a swatch for a selection. Show binding points for arrows and keep connections attached during moves and resizes. Provide a fast Markdown editor with highlighted code and live image preview. Let users tile, dock and save documents, protecting unsaved work. Middle-clicking the title bar of any document, file pane or preview closes it without saving or asking. The last file pane stays.
- Start with preview hidden. Allow docking and swapping in both directions. Keep its position when hidden. Follow the focused selection and keep navigation responsive while decoding.
- Zoom a focused image around the pointer from 1% to 2000% with the wheel. Drag to pan and double-click to fit.
- Support images, playable video and broad previews including audio, text, code, PDFs, folders and archives. Render Markdown files and color source code in the preview with the lexer that fences use. Provide a useful fallback for unknown files. On audio and video timelines, show the target position and time on hover. Click or drag to seek without toggling playback.
- Support multiple drives, USB keys and phones simultaneously. Handle connection, disconnection, locked devices and permission changes.
- Allow editing phone files through local copies and non-overwriting uploads where supported.
- Distinguish mounted paths from phone storage exposed through MTP or OS services. Offer only operations supported by the device.

## Mockup shortcuts
These are current prototype bindings. Keep them adaptable to each OS.
| Task | Keys |
| --- | --- |
| Undo and edit notes | Ctrl+Z undoes. Ctrl+Shift+Z and Ctrl+Y redo. Use Command on macOS. Keep field and document edits local. Share reversible file actions across file panes and protect changed files. In notes, as in VS Code, Ctrl+D adds the next match, Ctrl+Shift+L adds all and Ctrl+L selects lines. Apply edits at all cursors in one pass over the note and one undo step |
| Commands and devices | Ctrl+Shift+P, F1 or right-click the path for commands. Alt+D for devices. Ctrl+G opens a new canvas and Ctrl+M a new Markdown note |
| Navigate | Ctrl+L edits the path outside notes. Ctrl+F searches nested folders. Backspace or Alt+Up goes up. Alt+Left/Right goes back/forward. F5 refreshes |
| Browse | Arrows, Home, End, Page Up/Down and Enter. Space toggles preview. Ctrl+. toggles hidden files. Ctrl+Shift+. cancels a file operation. Escape dismisses the current interaction |
| Focus and layouts | Tab or Shift+Tab cycles panes. Alt+1 through Alt+4 chooses one, two, three or four panes |
| Arrange | Alt+R splits right, Alt+B splits below, Alt+S swaps and Alt+W closes the focused pane |
| Select and act | Ctrl+A selects all. Shift extends and Ctrl toggles selection. Shift+F10 opens the context menu |
