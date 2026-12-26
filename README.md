# Workbench

Workbench is a keyboard-driven desktop file manager. Two folders open side by side. Each pane keeps its own location, history, filter, selection and scroll position. The first pane starts in the working directory or the folder you pass on the command line. The second starts at home.

## Install from source

Clone the repository, open its directory and run one command as your normal user.

| Platform | Command |
| --- | --- |
| Linux | `./install.sh` |
| Windows x64 (PowerShell or cmd) | `.\install.cmd` |

Open **Workbench** from the application launcher or Start menu, or run `workbench2` in a new terminal. On Linux, make sure `~/.local/bin` is on your PATH. The installer creates starter settings and preserves existing ones.

Both launchers use this checkout’s build. Close Workbench, rebuild with `make` (in MSYS2 UCRT64 on Windows), then reopen it to see changes. Keep the checkout available. After `make clean`, rebuild before launching. If you move the checkout or switch clones, run the installer again to update the links.

- **Linux** installs under `~/.local` and respects XDG data and config locations. Rerun `./install.sh` to update the launcher icon. In a KDE session the installer also requests an icon refresh through `gdbus` when available. The script can request missing dependencies through pacman, apt or dnf. Your repositories must provide SDL 3.4 or newer and SDL3_ttf. On other distributions install the development packages listed below, curl and tar first.
- **Windows** adds a command under `%LOCALAPPDATA%\Programs\Workbench2\bin` to your user PATH. The script uses WinGet to install MSYS2 if missing. Set `MSYS2_ROOT` for a location other than `C:\msys64`. From an existing MSYS2 UCRT64 shell you can also run `./install.sh`.
- The first install needs internet access. If Blood 0.0.23 is missing, the script downloads a checksum-verified compiler into `build-tools/`.
- The installer removes the old Workbench Linux launcher, icon and matching file chooser registration. Sign out and back in if the old portal was active. On Windows it replaces Start menu and removes desktop shortcuts named `Workbench.lnk` pointing to `workbench\build\wb.exe`. The legacy app ran from source, so its checkout, build and user files stay intact. Running the old Linux binary again can recreate its launcher.

## Linux development

Use Blood 0.0.23, Clang 16 or newer, GNU Make and pkg-config. On Arch or EndeavourOS, install the native dependencies with the following command.

```sh
sudo pacman -S --needed clang make pkgconf sdl3 sdl3_ttf ffmpeg poppler-glib cairo glib2 libarchive librsvg wayland libxcb
```

Install [Blood 0.0.23](https://github.com/anomalyco/blood/releases/tag/v0.0.23) with its matching standard library. The first build fetches the pinned Blood fuzzy package. SDL 3.4 or newer is required for PNG export. librsvg enables SVG previews.

```sh
blood pkg fetch
make -j8
./build/workbench
./build/workbench ~/Pictures
```

On KDE, SDL selects a display backend automatically. Run `SDL_VIDEO_DRIVER=wayland ./build/workbench` to explicitly use Wayland. `make install` links `~/.local/bin/workbench2` to `build/workbench` and registers the menu entry and icon. Set `PREFIX` to use another location. This leaves the default file manager unchanged.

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
| Context menu icons | Open a terminal, open one file in the configured or default text editor, or compress to ZIP. A single archive shows Decompress instead and extracts into a new `.extracted` folder beside it |
| Remove | Delete uses trash when available. On Linux, it immediately deletes permanently if trash is unsupported. Shift+Delete requires confirmation for permanent removal |
| Stop a job | Ctrl+. |
| Edit configuration | Ctrl+, |

The Terminal and Editor buttons use installed application icons when available. On Linux, Workbench checks a supported `TERMINAL` executable name and KDE’s terminal preference before looking for a terminal launcher. Generic icons cover missing artwork.

## File transfers

Drag a file or folder onto another pane to copy it into that pane’s displayed directory. The whole pane lights up, including the rows. Drag any selected row to copy the whole selection. Escape cancels the drag. To move files, use Cut and Paste.

Drop files from other apps onto a pane, or drag local files out of the Workbench window into an app that accepts files. Workbench offers a copy and leaves the originals in place. Dragging preserves the clipboard. Copy virtual phone files to a local folder first to drag them to another app.

Copy and cut keep an internal snapshot for pasting between panes. Copy Path uses the system text clipboard. File operations reject collisions. Give the copy another name before transferring it to a folder containing the original. Cross-device moves verify file contents before removing each source. Cancellation or a failure during removal can leave some entries at both ends. Check the result before retrying. On Linux, a drive without a usable trash directory can trigger permanent deletion without confirmation. Other trash errors are reported without retrying as a permanent delete.

Quick navigation opens in the pane you choose. Places appear immediately. Devices refresh in the background while the popup is open. Local drives show used space on the bar and available space below it. Alt+D opens the device picker directly.

KDE uses the KIO MTP service from `kio-extras`. Windows uses Windows Portable Devices. Unlock the phone and enable file transfer. From an `mtp:/` location, copy selected files to a local pane, edit them locally and upload the edited copies under new names. Virtual phones support file transfers only. Direct editing, recursive folder transfers, replacement and deletion are disabled there. KDE can finish the current file before cancelling. Windows rejects unsupported reparse-point copies.

## Configuration

Workbench creates a copy of [the default settings](config.example.json) on first launch. Both installers create it during setup. Existing files are preserved. Save valid JSON to reload settings immediately. Invalid edits leave the last good settings active.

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

Choose installed executable and icon paths. On Windows use forward slashes or escaped backslashes. Row heights range from 18 to 48. The icon is optional. The target `current` represents empty space and list padding. Use `multiple` and a separate `"{paths}"` argument for a multi-selection of up to 256 items. `{dir}` is the containing directory. Arguments are passed directly to the executable. Only configure applications you trust.

## Automation and development

Run `./build/workbench --script examples/browse.wb` or keep a process connected over stdin with `--script -`. The [command reference](docs/automation.md) covers JSON responses, selection, jobs and preview control. [Architecture and measurements](design/architecture.md) describes ownership, limits and benchmarks. Run `make check` for the focused Blood checks.

The bundled JetBrains Mono fonts retain their [SIL Open Font License](assets/OFL.txt).
