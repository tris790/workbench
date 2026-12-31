# Workbench on Windows x64

## Install or update on Windows

Extract the entire `workbench-windows-x64.zip` into a fresh folder. Run **Workbench\install.cmd** as your normal user. This offline installer uses Windows PowerShell and includes the app, fonts and runtime DLLs. WSL, MSYS2, MinGW, Git, WinGet and Windows Terminal are optional. The ZIP is unsigned. The installer checks file integrity against the included manifest, which does not authenticate the publisher.

Open Workbench from Start, type `workbench2` in a new terminal or choose **Open in Workbench** on a folder or folder background in Explorer. Look under **Show more options** if necessary. The command leaves the default folder association unchanged. The executable runs from `%LOCALAPPDATA%\Programs\Workbench2\runtime`.

To update, close Workbench, extract the new ZIP separately and run its installer. It stages the replacement files together, restores the previous runtime if registration fails and preserves the settings and layout under `%APPDATA%\workbench2`. Updates are manual.

For portable use, launch **Workbench\workbench.exe** directly from the extracted folder. Keep the DLLs and `assets` beside it. The separate `workbench2.exe` is the installed command launcher.

## Optional WSL integration

Press **Alt+P** or **Alt+D** and choose a **WSL** distribution. Workbench reads per-user registrations without starting distributions during discovery. Press **Ctrl+L** to enter `\\wsl.localhost\Ubuntu\home` or `\\wsl$\Debian\home` directly. Use the installed distribution name. Inside that share, `/etc` opens its Linux directory and Parent stops at the distribution root. With Windows interoperability and PATH sharing enabled, `workbench2.exe .` also opens the host app from a WSL terminal.

| Action | Behavior |
| --- | --- |
| Enter on a file | Uses the Windows association. **Open with…** shows the Windows app picker. |
| Terminal | In WSL, opens a tab in the most recent Windows Terminal window using the pane’s distribution. A selected folder becomes the working directory. For files or empty space, it starts in the pane directory. Local folders open the same way, with a Windows PowerShell fallback. Set [`terminal`](usage.md#editor-and-terminal) to use another terminal. |
| Editor | In WSL, opens the selected file, folder or current directory in Windows VS Code through the WSL extension. Elsewhere it uses the configured [`editor`](usage.md#editor-and-terminal), then VS Code if installed, then Notepad. |
| Copy path | Copies a native Windows path. **Copy Linux path** gives the path inside the distribution for one entry or the current folder. |
| Drag and drop | Copies files and folders between panes. Explorer and other apps can exchange Windows file drops, including WSL UNC paths. The receiving app must accept those paths. |
| Delete in WSL | Asks for confirmation before permanent deletion. There is no Windows Recycle Bin fallback for these shares. |

Workbench checks for Linux-side edits in the background even when Windows misses a notification. Small directories are rechecked about every three seconds. Slow scans back off. Press **F5** to refresh immediately. Windows access permissions and naming restrictions apply. Recursive copies reject reparse points including symlinks.

### Set up the WSL shortcuts

Install [Windows Terminal](https://learn.microsoft.com/en-us/windows/terminal/install) on Windows and enable its `wt.exe` app execution alias. For **Editor**, install [VS Code on Windows and its WSL extension](https://code.visualstudio.com/docs/remote/wsl). No SSH configuration is needed. VS Code sets up its server inside the distribution on first connection. These shortcuts are optional for browsing and copying files.

Press **Ctrl+,** to edit `%APPDATA%\workbench2\config.json`. The `quickActions` list controls the icon row. For a portable VS Code installation, change `executable` in both WSL Editor entries to the full path, for example `"D:/Tools/VS Code/Code.exe"`. Keep `--file-uri` for files and `--folder-uri` for folders. If an older config omits the list, copy it from the bundled `config.example.json` to customize it. Set `"quickActions": []` to remove all default icons.

An action with `"scope": "wsl"` appears in WSL panes and launches on Windows by default. The following placeholders each occupy one argument.

| Argument | Example for Ubuntu |
| --- | --- |
| `{wslExe}` | `C:\Windows\System32\wsl.exe` |
| `{distro}` | `Ubuntu` |
| `{linuxPath}` | `/home/sam/My site` |
| `{wslUri}` | `vscode-remote://wsl+Ubuntu/home/sam/My%20site` |

Use `"wsl": true` only for an executable installed inside the distribution. This runs it through `wsl.exe --distribution … --cd … --exec …` with the pane as its working directory. The placeholders `{path}`, `{dir}` and `{paths}` use Linux paths in this case. Windows applications receive Windows paths for those placeholders. Workbench passes arguments directly without shell expansion.

## Network folders

Press Ctrl+L, type or paste `\\server\share`, `\\server\share\folder` or a mapped drive such as `Z:`, and press Enter. Forward slashes also work. Parent navigation stops at the share or drive root. Workbench uses your Windows session’s access and requires the share name. If Windows needs credentials, connect in File Explorer first.

## Automation

A controller can launch `workbench.exe --script -` with redirected standard input and output. Write one command per line, flush the pipe and read one JSON line for each `state`, `list`, `commands` or `metrics` query. For example, this PowerShell session waits for the initial directory to load, reads a snapshot and closes the application.

```powershell
$setup = [Diagnostics.ProcessStartInfo]::new()
$setup.FileName = (Resolve-Path .\Workbench\workbench.exe).Path
$setup.Arguments = '--script -'
$setup.UseShellExecute = $false
$setup.RedirectStandardInput = $true
$setup.RedirectStandardOutput = $true
$setup.StandardOutputEncoding = [Text.Encoding]::UTF8
$app = [Diagnostics.Process]::Start($setup)
$app.StandardInput.WriteLine('wait')
$app.StandardInput.WriteLine('state')
$app.StandardInput.Flush()
$app.StandardOutput.ReadLine() | ConvertFrom-Json
$app.StandardInput.WriteLine('quit')
$app.StandardInput.Close()
$app.WaitForExit()
```

## Windows smoke test

From the checkout, run `.\scripts\windows\test-host.ps1 -Exe .\Workbench\workbench.exe` against the extracted package. Add `-WslFolder '\\wsl.localhost\Ubuntu\tmp'` to exercise both filesystems. The test restricts the app's PATH to Windows directories, uses temporary settings and checks pane dragging, menus, external changes, selection and copy back. Also test an Explorer drop in each direction and launch each handler interactively. Copy a canvas selection and paste it into a browser, Paint and another canvas. Native Windows and WSL behavior still need testing on real hardware.

## Build locally

You need WSL with Ubuntu 24.04 or newer, or another distribution with Clang 16+. Nothing else is installed on Windows. From PowerShell in the checkout, build with:

```powershell
wsl bash ./build-windows.sh
```

Or run `./build-windows.sh` in a WSL or x86-64 Linux terminal. The first run installs the Linux build tools, which may ask for your Linux password, then downloads Blood 0.0.23 and about 300 MB of pinned Windows libraries to `~/.cache/workbench2-build`. Later runs reuse them. The result is `build-windows/workbench.exe` and a shareable `build-windows/workbench-windows-x64.zip`.

The repository's `.\install.cmd` is the **source** installer. It runs the same build in WSL, then registers this checkout's build with Windows. Keep the checkout on a Windows drive such as `C:`. Close the app before rebuilding and reinstall if the checkout moves.

The libraries are prebuilt MSYS2 packages, fetched directly and checked against [sdk.lock](../scripts/windows/sdk.lock). MSYS2 itself is not needed. Run `python3 scripts/windows/update-sdk.py` to move to newer versions.

### Build with MSYS2 instead

Use the **UCRT64** terminal from [MSYS2](https://www.msys2.org/docs/environments/). Install [Blood 0.0.23](https://github.com/anomalyco/blood/releases/tag/v0.0.23) and its matching standard library using the [Blood Windows instructions](https://github.com/anomalyco/blood/blob/v0.0.23/docs/windows-bootstrap.md). Keep the source checkout on a local drive with LF line endings.

```bash
pacman -Syu
```

If MSYS2 asks to restart, reopen UCRT64, finish the update, then run the following commands in the checkout.

```bash
pacman -S --needed make git zip \
  mingw-w64-ucrt-x86_64-{clang,lld,llvm-tools,pkgconf,sdl3,sdl3-ttf,ffmpeg,poppler,pango,libarchive,librsvg}
export PATH="$PATH:$(cygpath -u "$LOCALAPPDATA")/Programs/Blood/bin"
blood --version
blood pkg fetch
make -j8
./build-windows/workbench.exe
```

Run `make -j8 portable` for a personal ZIP in `build-windows/`. The packaging step follows PE imports into the UCRT64 package directory and copies runtime libraries, their available license files, the sample config and the bundled fonts. Media codecs account for much of the download. Rebuild after updating the toolchain or runtime packages.

## How the build works

Blood 0.0.23 supports Windows experimentally. Its static library target currently supports Linux and Apple. On Windows the Makefile asks Blood to emit Windows LLVM IR and the embedded application manifest. Clang and LLD compile these modules alongside the C host into one GUI executable. `build-windows.sh` cross-compiles this way by setting `WINDOWS=1` and a cross-target `CC`.

The IR output omits the generated header. Keep [the small Windows ABI header](../scripts/windows/wb_core.h) aligned with the declarations generated by the Unix build when changing Blood exports.
