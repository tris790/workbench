# Workbench

Workbench is a keyboard-driven desktop file manager. Two folders open side by side. Each pane keeps its own location, history, filter, selection and scroll position. The first pane starts in the working directory or the folder you pass on the command line. The second starts at home.

## Linux

Use Blood 0.0.23, Clang 16 or newer, GNU Make and pkg-config. On Arch or EndeavourOS, install the native dependencies with the following command.

```sh
sudo pacman -S --needed clang make pkgconf sdl3 sdl3_ttf ffmpeg poppler-glib cairo glib2 libarchive librsvg
```

Install [Blood 0.0.23](https://github.com/anomalyco/blood/releases/tag/v0.0.23) with its matching standard library. The first build fetches the pinned Blood fuzzy package. SDL 3.4 or newer is required for PNG export. librsvg enables SVG previews.

```sh
make -j8
./build/workbench
./build/workbench ~/Pictures
```

On KDE, SDL selects a display backend automatically. Run `SDL_VIDEO_DRIVER=wayland ./build/workbench` to explicitly use Wayland. Optional `make install` installs the executable, assets, menu entry and `workbench2` launcher under `~/.local`. Set `PREFIX` to use another location. This leaves the default file manager unchanged.

## Windows and macOS

See the [Windows x64 build and portable package guide](docs/windows.md). Extract the whole archive before launching Workbench. The Windows executable has been cross-linked and checked for missing imports. It still needs a native Windows run.

The Makefile also includes a macOS arm64 target and the platform layer includes Finder trash and mounted volumes. That build is unverified. Virtual phone storage currently targets Linux KDE and Windows.

## Navigation

Type a few letters to narrow the active pane. The first match is selected. For example, type `fld1` and press Enter on `folder1`. The filter becomes `folder1/`. Type again to search inside. Deleting `/folder2/bla` from `folder1/folder2/bla` shows the contents of `folder1`. Ctrl+Enter keeps the current search folder. Escape restores the pre-search pane. Only immediate children are matched. Both `./` and `../` move up in the filter. Use `/` for the filesystem root and `~/` for home.

| Action | Controls |
| --- | --- |
| Find commands and settings | F1, Ctrl+Shift+P or right-click the path |
| Quick navigation | Click the button left of a pane's path or press Alt+P. Type to filter, then press Enter. Escape closes the popup |
| Switch panes or browse devices | Tab, Shift+Tab, Alt+D |
| Edit path | Click the path or press Ctrl+L. Enter navigates and Escape cancels |
| Navigate | Backspace or Alt+Up, Alt+Left/Right, Alt+Home, F5 |
| Select | Arrows, Home, End, Page Up/Down, Shift range, Ctrl-click, Ctrl+A |
| Open | Enter or double-click. Files use their associated application |
| Change layout | Alt+1 through Alt+4, Alt+R to split right, Alt+B to split below, Alt+W to close, Alt+S to swap |
| Arrange | Drag a path to another pane's center to swap or edge to dock. Drag dividers to resize and double-click to balance |
| Preview | Space, or use the palette while filtering. Resize the preview by dragging its divider |
| Inspect an image | Wheel over the preview from 1% to 2000%, drag to pan, double-click to fit. Ctrl+1 gives actual size |
| Play media | Click the preview or press Ctrl+Space. Left/Right seek when the preview has focus |
| File actions | Right-click or Shift+F10, F2 rename, Ctrl+Shift+N new folder, Ctrl+C/X/V copy, cut and paste, Ctrl+Shift+C copy path |
| Remove | Delete sends to trash. Shift+Delete requires confirmation for permanent removal |
| Stop a job | Ctrl+. |
| Edit configuration | Ctrl+, |

## File transfers

Copy and cut keep an internal snapshot for pasting between panes. Copy Path uses the system text clipboard. File operations reject collisions. Give the copy another name before transferring it to a folder containing the original. Cross-device moves verify file contents before removing each source. Cancellation or a failure during removal can leave some entries at both ends. Check the result before retrying. A failed trash request leaves the original in place.

Quick navigation opens in the pane you choose. Places appear immediately. Devices refresh in the background while the popup is open. Local drives show used space on the bar and available space below it. Alt+D opens the device picker directly.

KDE uses the KIO MTP service from `kio-extras`. Windows uses Windows Portable Devices. Unlock the phone and enable file transfer. From an `mtp:/` location, copy selected files to a local pane, edit them locally and upload the edited copies under new names. Virtual phones support file transfers only. Direct editing, recursive folder transfers, replacement and deletion are disabled there. KDE can finish the current file before cancelling. Windows rejects unsupported reparse-point copies.

## Configuration

Workbench creates a copy of [the default settings](config.example.json) on first launch. Existing files are preserved. Save valid JSON to reload settings immediately. Invalid edits leave the last good settings active.

| Platform | Configuration file |
| --- | --- |
| Linux | `$XDG_CONFIG_HOME/workbench2/config.json` or `~/.config/workbench2/config.json` |
| Windows | `%APPDATA%\workbench2\config.json` |
| macOS | `~/Library/Application Support/workbench2/config.json` |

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

Set `layout` to 1–4 for the matching pane preset. Set `previewWidth` to 0 for automatic sizing or specify a width in pixels. Sort by `name`, `size`, `date` or `kind`. These preferences apply on startup and when their values change, so unrelated edits preserve your pane arrangement.

The order of `places` sets the order in every pane. Home, Downloads, Pictures and Documents use the system locations by default. Add your own name and path to pin a folder. Relative paths start at your home folder. Use `"places": []` for drives only.

Choose installed executable and icon paths. On Windows use forward slashes or escaped backslashes. Row heights range from 18 to 48. The icon is optional. The target `current` represents empty space and list padding. Use `multiple` and a separate `"{paths}"` argument for a multi-selection of up to 256 items. `{dir}` is the containing directory. Arguments are passed directly to the executable. Only configure applications you trust.

## Automation and development

Run `./build/workbench --script examples/browse.wb` or keep a process connected over stdin with `--script -`. The [command reference](docs/automation.md) covers JSON responses, selection, jobs and preview control. [Architecture and measurements](design/architecture.md) describes ownership, limits and benchmarks. Run `make check` for the focused Blood checks.

The bundled JetBrains Mono fonts retain their [SIL Open Font License](assets/OFL.txt).
