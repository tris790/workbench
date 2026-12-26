# Using Workbench

## Navigation

Type a few letters to narrow the active pane. The first match is selected. For example, type `fld1` and press Enter on `folder1`. The filter becomes `folder1/`. Type again to search inside. Deleting `/folder2/bla` from `folder1/folder2/bla` shows the contents of `folder1`. Ctrl+Enter keeps the current search folder. Escape restores the pre-search pane. Only immediate children are matched. Both `./` and `../` move up in the filter. Use `/` for the filesystem root and `~/` for home.

| Action | Controls |
| --- | --- |
| Find commands and settings | F1, Ctrl+Shift+P or right-click the path |
| Quick navigation | Click the button left of a pane's path or press Alt+P. Type to filter, then press Enter. Escape closes the popup |
| Switch panes or browse devices | Tab, Shift+Tab, Alt+D |
| Jump to a folder | Click its name in the path bar |
| Edit path | Click a slash or empty space in the path bar, or press Ctrl+L. Enter navigates and Escape cancels |
| Navigate | Backspace or Alt+Up, Alt+Left/Right, Alt+Home, F5 |
| Select | Arrows, Home, End, Page Up/Down, Shift range, Ctrl-click, Ctrl+A |
| Open | Enter or double-click. Files use their associated application |
| Change layout | Alt+1 through Alt+4, Alt+R to split right, Alt+B to split below, Alt+W to close, Alt+S to swap |
| Arrange | Alt-drag a file pane or the preview, or drag a path. Drop on another pane's center to swap or an edge to dock. Escape cancels |
| Resize | Drag a divider to resize or double-click it to balance |
| Preview | Space, or use the palette while filtering. Drag its divider to resize. Hiding the preview preserves its position |
| Inspect an image | Wheel over the preview from 1% to 2000%, drag to pan, double-click to fit. Ctrl+1 gives actual size |
| Play media | Click the preview or press Ctrl+Space. Left/Right seek when the preview has focus |
| File actions | Right-click or Shift+F10, F2 rename, Ctrl+Shift+N new folder, Ctrl+C/X/V copy, cut and paste, Ctrl+Shift+C copy path |
| Context menu icons | Open a terminal, open a file or folder in the editor, or compress to ZIP. [WSL shortcuts](windows.md#optional-wsl-integration) use Windows Terminal and host VS Code. A single archive shows Decompress instead and extracts into a new `.extracted` folder beside it |
| Remove | Delete uses trash when available. On Linux, it immediately deletes permanently if trash is unsupported. Shift+Delete requires confirmation for permanent removal |
| Stop a job | Ctrl+. |
| Edit configuration | Ctrl+, |

Right-click a folder and choose **Editor** to open it in your configured editor. Right-click empty space or list padding to open the pane’s current directory. The editor must support opening folders. If your older local `edit-file` action has `"targets": ["file"]`, remove that field to use the new defaults.

The Terminal and Editor buttons use installed application icons when available. On Linux, Workbench checks a supported `TERMINAL` executable name and KDE’s terminal preference before looking for a terminal launcher. Generic icons cover missing artwork.

## Unicode text

Workbench reads UTF-8 filenames, previews, settings and scripts. Search treats equivalent spellings such as `é` and `e` followed by a combining accent as a match. Copy Path, rename and other file actions use the exact name on disk. On Unix, Workbench skips names with invalid UTF-8 and reports a warning.

Editing and preview wrapping keep combining marks and joined emoji together. Workbench uses installed fonts for characters missing from JetBrains Mono. If a script or emoji appears as a box, install a font covering it and restart Workbench.

ZIP files use UTF-8 for international names. The archive reader or destination filesystem can normalize names during extraction. If two files would use the same path, extraction stops and discards the incomplete result.

## File transfers

Drag a file or folder onto another pane to copy it into that pane’s displayed directory. The whole pane lights up, including the rows. Drag any selected row to copy the whole selection. Escape cancels the drag. To move files, use Cut and Paste.

Drop files from other apps onto a pane, or drag local files out of the Workbench window into an app that accepts files. Workbench offers a copy and leaves the originals in place. Dragging preserves the clipboard. Copy virtual phone files to a local folder first to drag them to another app.

Copy and cut keep an internal snapshot for pasting between panes. Copy Path uses the system text clipboard. File operations reject collisions. Give the copy another name before transferring it to a folder containing the original. Cross-device moves verify file contents before removing each source. Cancellation or a failure during removal can leave some entries at both ends. Check the result before retrying. On Linux, a drive without a usable trash directory can trigger permanent deletion without confirmation. Other trash errors are reported without retrying as a permanent delete.

Quick navigation opens in the pane you choose. Places appear immediately. Devices refresh in the background while the popup is open. Local drives show used space on the bar and available space below it. Alt+D opens the device picker directly.

KDE uses the KIO MTP service from `kio-extras`. Windows uses Windows Portable Devices. Unlock the phone and enable file transfer. From an `mtp:/` location, copy selected files to a local pane, edit them locally and upload the edited copies under new names. Virtual phones support file transfers only. Direct editing, recursive folder transfers, replacement and deletion are disabled there. KDE can finish the current file before cancelling. Windows rejects unsupported reparse-point copies.

## Configuration

Workbench creates a copy of [the default settings](../config.example.json) on first launch. Both installers create it during setup. Existing files are preserved. Save valid JSON to reload settings immediately. Invalid edits leave the last good settings active.

| Platform | Configuration file |
| --- | --- |
| Linux | `$XDG_CONFIG_HOME/workbench2/config.json` or `~/.config/workbench2/config.json` |
| Windows | `%APPDATA%\workbench2\config.json` |
| macOS | `~/Library/Application Support/workbench2/config.json` |

Workbench saves the normal window size, pane order, split sizes, focus, and preview placement and visibility to `layout.json` beside the config. With `WORKBENCH_CONFIG`, it appends `.layout.json` to the specified filename. Workbench centers the window at startup where supported. On native Wayland the compositor controls initial placement. Window resizing is saved after 400 ms of inactivity or on exit. Folders, filters and selection start fresh. Choose a layout preset to reset the splits, or remove the layout file while Workbench is closed to restore the configured defaults.

Press **Ctrl+,** or choose **Open config.json in text editor** from the command palette. An empty `editor` uses the desktop plain-text handler on Linux, Notepad on Windows and TextEdit on macOS. To use a specific editor, set `editor` to its executable name or path without arguments. Workbench passes the filename as one argument. Set `WORKBENCH_CONFIG` to use a different config file.

```json
{
  "editor": "",
  "layout": 2,
  "preview": false,
  "previewWidth": 0,
  "sortBy": "name",
  "sortDescending": false,
  "rowHeight": 28,
  "showHidden": false,
  "thumbnails": true,
  "smoothScroll": true,
  "size": true,
  "date": true,
  "kind": false,
  "places": [
    { "name": "Home" },
    { "name": "Downloads" },
    { "name": "Pictures" },
    { "name": "Studio", "path": "~/Studio" }
  ],
  "keys": { "F6": "swap", "Ctrl+T": "split right" },
  "actions": [
    {
      "name": "Open in editor",
      "executable": "/usr/bin/code",
      "icon": "/usr/share/pixmaps/visual-studio-code.png",
      "arguments": ["--new-window", "{path}"],
      "targets": ["file", "folder", "current"]
    }
  ]
}
```

Set `layout` to 1–4 for the matching pane preset. Set `previewWidth` to 0 for automatic sizing or specify a width in pixels for the default sidebar. A docked preview uses its split size until you choose a layout preset. Sort by `name`, `size`, `date` or `kind`. These preferences apply on startup and when their values change, so unrelated edits preserve your pane arrangement.

The order of `places` sets the order in every pane. Home, Downloads, Pictures and Documents use the system locations by default. Add your own name and path to pin a folder. Relative paths start at your home folder. Use `"places": []` for drives only.

Edit `quickActions` to reorder, rename, replace or remove the default context menu icons. Removing the whole key restores the shipped list for older configurations. Use `"quickActions": []` to hide them all. The separate `actions` list still adds custom icons and command palette entries.

A quick action needs a `name` and either a built-in `command` (`terminal`, `edit-file`, `compress` or `decompress`) or an `executable`. Setting both overrides the program for that command. For `terminal`, the target path is the selected directory or the pane directory. The two archive commands match complementary selections. Use `scope` to choose `local` (outside WSL), `wsl` or `all` (default). Limit `targets` to any of `file`, `folder`, `current` and `multiple`. For example, this list shows only a terminal and a file editor.

```json
{
  "quickActions": [
    { "name": "Shell", "command": "terminal", "scope": "local" },
    { "name": "Edit", "command": "edit-file", "scope": "local", "targets": ["file"] }
  ]
}
```

Choose installed executable and icon paths. On Windows use forward slashes or escaped backslashes. Row heights range from 18 to 48. The icon is optional. The target `current` represents empty space and list padding. Use `multiple` and a separate `"{paths}"` argument for a multi-selection of up to 256 items. `{dir}` is the containing directory. Arguments are passed directly to the executable. Only configure applications you trust.

## Automation and development

Run `./build/workbench --script docs/examples/browse.wb` or keep a process connected over stdin with `--script -`. The [command reference](automation.md) covers JSON responses, selection, jobs and preview control. [Architecture and measurements](../design/architecture.md) describes ownership, limits and benchmarks. Run `make check` for the focused Blood checks.
