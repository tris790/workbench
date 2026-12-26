# Controlling Workbench

Pass one UTF-8 file to `--script FILE`, or use `--script -` to send lines over stdin. Each line contains a command, one space, then its argument. The rest of the line is literal, including spaces and quotes. Use forward slashes for paths. Blank lines and lines beginning with `#` are ignored. Lines must be shorter than 65,535 bytes.

The script uses the same model, selection and commands as the window. It runs with your file permissions. Only run trusted scripts. A file without `quit` leaves the window open for interactive use. Closing stdin requests exit. Include `wait` before exiting if a job must finish. No network control endpoint is opened.

```sh
printf 'cd src\nwait\nselect core\nopen\nwait\nstate\nlist 0 10\nquit\n' | ./build/workbench --script -
```

Agents can keep the child alive and write multiple batches. Send `wait` followed by `state` and read one JSON line to synchronize. Only queries produce stdout. For offscreen use on Linux, set `SDL_VIDEO_DRIVER=dummy` and optionally `SDL_AUDIO_DRIVER=dummy`. This exercises the software renderer with a separate clipboard. Use a real display for display performance measurements.

| Command | Effect |
| --- | --- |
| `commands` | List command IDs for palette entries and key bindings |
| `state` | Return panes in visual order, bounds, focused pane number, active modes, filter, cursor, selected count, errors, preview and menu choices |
| `list [start [limit]]` | Read the focused pane in display order. Starts at zero and defaults to 100 entries. Up to 4,096 per page |
| `metrics` | Report SDL drivers, initial paint and first rows in ms, input-frame count and p95 to renderer submission for the last 2,048 measured frames |
| `wait` or `wait idle` | Wait for active scans, visible metadata, scrolling, jobs, device discovery and the selected preview. Times out after 60 seconds. Background icon decoding may continue |
| `wait 300` | Delay the next command by 300 ms while the UI continues running |
| `cd PATH`, `parent`, `back`, `forward`, `home`, `refresh` | Navigate the focused pane. Path arguments can be relative |
| `filter QUERY`, `filter`, `commit` | Set the query, clear it or keep its current directory |
| `select NAME`, `extend NAME`, `toggle NAME`, `all`, `clear`, `open` | Select by exact displayed basename, modify selection or open the cursor. Use `wait` after changing location or filter before selecting by name |
| `scroll ROWS` | Scroll by a signed number of rows |
| `focus N`, `next`, `previous`, `layout N` | Focus a one-based pane or choose a preset from 1 to 4 |
| `split right`, `split bottom`, `swap [N]`, `close`, `balance` | Rearrange panes |
| `dock 2 left`, `resize root 600` | Dock at left, right, top or bottom. Resize a split in thousandths of its parent |
| `column size`, `sort date`, `density`, `hidden`, `thumbnails` | Toggle settings. Columns accept size, kind and date. Sorting adds name. Repeat the current sort to reverse it |
| `preview on`, `preview off`, `preview-width 520` | Control the preview. Width 0 resets automatic sizing |
| `play`, `seek -5`, `zoom 2000`, `zoom fit`, `pan 40 -12` | Control playback, seek in seconds, zoom in percent, pan by pixels |
| `mkdir NAME`, `rename NAME`, `copy`, `cut`, `paste`, `trash`, `cancel` | File operations on the active pane. Paste targets the displayed directory. Wait after each submitted job |
| `delete`, then `confirm` | Request and confirm permanent deletion. `key Escape` dismisses the prompt |
| `palette [SEARCH]`, `devices`, `context`, `action 0` | Open commands and menus or invoke a configured action by zero-based index |
| `places [SEARCH]` | Open quick navigation for the focused pane. Use `wait` to include drives, `state` to read choices and `key Enter` to open the highlighted result |
| `config` | Open the active config file in a text editor. `state.config` reports its path. `wait` waits for the launch request to finish |
| `key Ctrl+L`, `text VALUE`, `key Enter` | Drive the normal key and text handlers, including path and filter editing |
| `click X Y`, `right X Y`, `down X Y`, `motion X Y`, `up X Y`, `wheel X Y DELTA` | Use logical window coordinates for pointer interactions |
| `capture PATH` | Save the current frame to a new PNG file. Existing files are protected |
| `recover`, `quit` | Clear a reported failure or end the session |

A failed command such as a missing selection blocks further mutations until `recover`. Inspect `state.error` and the individual pane errors after every operation. A script that exits with an uncleared command failure returns status 1. Launches and directory I/O can report errors asynchronously. The protocol addresses the process you launched. It does not take over a different running instance.
