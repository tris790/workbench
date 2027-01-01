# Controlling Workbench

Pass one UTF-8 file to `--script FILE`, or use `--script -` to send lines over stdin. Each line contains a command, one space, then its argument. The rest of the line is literal, including spaces and quotes. Use forward slashes for paths. Blank lines and lines beginning with `#` are ignored. Lines must be shorter than 65,535 bytes.

The script uses the same model, selection and commands as the window. Layout changes and pane folders persist across runs, so start with an absolute `cd` unless the config is new. Set `WORKBENCH_CONFIG` to a separate config path to isolate scripted layouts. It runs with your file permissions. Only run trusted scripts. A file without `quit` leaves the window open for interactive use. Closing stdin requests exit. Include `wait` before exiting if a job must finish. No network control endpoint is opened.

```sh
printf 'cd %s/src\nwait\nselect core\nopen\nwait\nstate\nlist 0 10\nquit\n' "$PWD" | ./build/workbench --script -
```

Agents can keep the child alive and write multiple batches. Send `wait` followed by `state` and read one JSON line to synchronize. Only queries produce stdout. For offscreen use on Linux, set `SDL_VIDEO_DRIVER=dummy` and optionally `SDL_AUDIO_DRIVER=dummy`. This exercises the software renderer with a separate clipboard. Use a real display for display performance measurements.

| Command | Effect |
| --- | --- |
| `commands` | List command IDs for palette entries and key bindings |
| `undo`, `redo` | Reverse or reapply an edit in the focused field, filter or document, or a file operation across panes. Use `wait` after file actions. The default keys are `Ctrl+Z`, `Ctrl+Shift+Z` and `Ctrl+Y` |
| `state` | Return panes in visual order, bounds, focused pane number, active modes, filter, cursor, selected count, errors, preview, `previewBounds` (empty when hidden), menu choices and the zero-based highlighted `choice` |
| `list [start [limit]]` | Read the focused pane in display order. Starts at zero and defaults to 100 entries. Up to 4,096 per page |
| `metrics` | Report SDL drivers, initial paint and first rows in ms, input-frame count and p95 to renderer submission for the last 2,048 measured frames |
| `wait` or `wait idle` | Wait for active scans, visible metadata, scrolling, jobs, device discovery and the selected preview. Times out after 60 seconds. Background icon decoding may continue |
| `wait 300` | Delay the next command by 300 ms while the UI continues running |
| `cd PATH`, `parent`, `back`, `forward`, `home`, `refresh` | Navigate the focused pane. Path arguments can be relative |
| `filter QUERY`, `filter`, `commit` | Set the query, close the filter as Escape does or keep its current directory |
| `nested`, `nested QUERY` | Toggle the nested search as Ctrl+F does, or set its query. Names in `list` and `select` are then paths relative to the folder. `state` reports `nested` for each pane |
| `select NAME`, `extend NAME`, `toggle NAME`, `all`, `clear`, `open` | Select by exact displayed basename, modify selection or open the cursor. Use `wait` after changing location or filter before selecting by name |
| `scroll ROWS` | Scroll by a signed number of rows |
| `focus N`, `next`, `previous`, `layout N` | Focus a one-based pane or choose a preset from 1 to 4 |
| `split right`, `split bottom`, `swap [N]`, `close`, `balance` | Rearrange panes |
| `dock 2 left`, `resize root 600` | Dock at left, right, top or bottom. Resize a split in thousandths of its parent |
| `canvas [PATH]`, `markdown [PATH]`, `edit-document` | Create a tile, open a saved board or note by path, or edit the selected text file. Use `wait` after loading |
| `save [PATH]`, `save-as [PATH]`, `export [PATH]`, `export-transparent [PATH]` | Save the focused document, save a new copy, or export a canvas as PNG with its background (dark when none is set) or a transparent one. Omitting a required path opens a prompt. Use `wait` before relying on the result |
| `maximize`, `key F11` | Maximize the focused document or restore the previous tiles |
| `column size`, `sort date`, `density`, `hidden`, `thumbnails` | Toggle settings. Columns accept size, kind and date. Sorting adds name. Repeat the current sort to reverse it |
| `preview on`, `preview off`, `preview-width 520` | Show or hide the preview. Width controls the default sidebar (0 for automatic sizing). Use the split divider after docking |
| `play`, `seek -5`, `zoom 2000`, `zoom fit`, `pan 40 -12` | Control playback, seek in seconds, zoom in percent, pan by pixels |
| `mkdir NAME`, `new-file NAME`, `rename NAME`, `copy`, `cut`, `paste`, `trash`, `cancel` | File operations on the active pane. Paste targets the displayed directory. Wait after each submitted job |
| `terminal`, `edit-file`, `quick 0` | Run the first matching configured terminal or editor, or a specific quick action by zero-based index in `quickActions`. Scope and target filters apply |
| `compress`, `decompress` | Create a ZIP or extract one archive. Wait for archive jobs |
| `delete`, then `confirm` | Request and confirm permanent deletion. `key Escape` dismisses the prompt |
| `palette [SEARCH]`, `devices`, `context`, `action 0` | Open commands and menus or invoke a configured action by zero-based index |
| `places [SEARCH]` | Open quick navigation for the focused pane. Use `wait` to include drives, `state` to read choices and `key Enter` to open the highlighted result |
| `config` | Open the active config file in a text editor. `state.config` reports its path. `wait` waits for the launch request to finish |
| `key Ctrl+L`, `text VALUE`, `key Enter` | Drive the normal key and text handlers, including path and filter editing |
| `click X Y [COUNT]`, `middle X Y`, `right X Y`, `down X Y [Alt]`, `motion X Y`, `up X Y`, `wheel X Y DELTA` | Use logical window coordinates. Press on a row, move over another pane and release to copy the selection. Follow with `wait`. COUNT is the system's running click count, so a double-click is `click X Y` then `click X Y 2`. Use `down X Y Alt` to drag the pane or preview itself |
| `capture PATH` | Save the current frame to a new PNG file. Existing files are protected |
| `recover`, `quit` | Clear a reported failure or end the session |

A failed command such as a missing selection blocks further mutations until `recover`. Inspect `state.error` and the individual pane errors after every operation. A script that exits with an uncleared command failure returns status 1. Launches and directory I/O can report errors asynchronously. The protocol addresses the process you launched. It does not take over a different running instance.

## Undo and redo checks

On Linux, run `python3 scripts/test-history.py` after building. It uses temporary files and an isolated Trash to test both redo shortcuts, focus, multi-item operations, collisions, partial failures and changes on disk.

## Document checks

For each tile, `state` reports `document` (empty, `canvas` or `markdown`), `filename`, `modified`, `status`, `busy` and `bounds`. When `expanded` is true the other panes remain in the layout with zero bounds. Use `key`, `text`, `down`, `motion`, `up` and `wheel` to drive the editors. The `close` command prompts on unsaved edits. An explicit script `quit` or stdin EOF ends the session without prompting. Save and wait first to retain edits.

On Linux, run `make check-documents` with Python 3 and Pillow installed. This tests the canvas codec, deep zoom, drawing, local image links, code colors, text editing, pane controls and file conflict handling using temporary files.

## Audio preview checks

Run `python3 scripts/test-audio.py` after building. It captures a 24 kHz mono WAV through SDL's disk driver and checks for missing samples and clicks at packet boundaries. The test runs silently.

## Unicode checks

On Linux, run `python3 scripts/test-unicode.py` after building. It needs Pillow and a filesystem that can store both composed and decomposed spellings of the same name. The test uses temporary files and SDL's dummy driver to check search, editing, clipboard text, preview rendering and ZIP contents. Scripts and JSON settings may start with a UTF-8 byte order mark.

## App launch checks

On Linux, run `bash scripts/test-launch.sh` after building. It needs `jq` and a systemd user session. It starts fake windowless apps as the terminal, a custom program and a default application, and checks that each app and its children leave Workbench's systemd unit. It also checks the arguments and working directory passed by the `terminal` and `editor` settings.

## Restart checks

Run `python3 scripts/test-folders.py` after building. It restarts Workbench with a temporary config and checks that each pane reopens in its folder, including after a swap, a split and a deleted folder. It also checks that only two clicks on the same entry open it.

## Nested search checks

Run `python3 scripts/test-nested.py` after building. It searches a temporary tree and checks matching, skipped folders, links, Unicode names, renaming, copying and deleting nested results.

## File drag checks

Run `bash scripts/test-drag.sh` after building. It checks multi-selection, cancellation, list padding and clipboard preservation using temporary directories.

For the native Wayland regression, use a disposable video and two different folders. Copy some text to the system clipboard, then drag the video out of Workbench onto a local browser file input. Change the clipboard text and repeat. Check that the browser sees the full file size, Workbench stays open and the latest clipboard text still pastes. Drag out once more, return to the other pane before releasing, and compare the copy with the original. The desktop supplies a real pointer button serial for these gestures, so scripted motion alone cannot exercise them.

## Scroll checks

Run `bash scripts/test-scroll.sh` after building with jq installed. It mixes wheel and pointer events to check that menu highlights and file lists never jump back.

## Long file operations

While a job runs, `state.message` describes the action. `state.progress` is -2 while the bar is hidden, -1 for an animated bar, or 0–100 for the percentage of top-level selections processed. The bar appears after two seconds and disappears when the job ends. Ctrl+Shift+. cancels the job.

On Linux, run `bash scripts/test-progress.sh` after building with Clang and jq installed. The test deletes 200 temporary files with a 50 ms delay per deletion. It checks that the bar stays hidden at 1.7 seconds, appears by 2.3 seconds, advances and disappears after completion. Set `SDL_VIDEO_DRIVER=wayland` to watch the test.
