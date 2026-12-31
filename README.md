# Workbench

Workbench is a keyboard-driven file manager that opens two folders side by side. Type to filter files, press **Space** to preview a selection, and drag files across panes to copy them. Each pane keeps its own history, filter and selection.

Use the button beside a path or press **F1** to open a [canvas or Markdown note](docs/usage.md#canvas-and-markdown) alongside your files.

See the [user guide](docs/usage.md) for shortcuts, file transfers and custom actions.

## Install

**Windows x64** — Extract the complete `workbench-windows-x64.zip` and run `Workbench\install.cmd` to install or update for your account. The package works offline without WSL, MSYS2, MinGW or a compiler. For portable use, open `Workbench\workbench.exe` directly. See [Windows installation and optional WSL support](docs/windows.md).

### Install from source

Clone the repository and run the installer from its root as your normal user. The first source install needs internet access.

```sh
git clone https://github.com/tris790/workbench.git
cd workbench
```

| Platform | Command | Setup |
| --- | --- | --- |
| Linux | `./install.sh` | Uses pacman, apt or dnf for missing dependencies. Your repositories need SDL 3.4+ and SDL3_ttf. |
| Windows x64 | `.\install.cmd` | Run in PowerShell or Command Prompt. Builds inside WSL (Ubuntu 24.04 or newer) and installs no build tools on Windows. |

Open **Workbench** from the application launcher or Start menu, or run `workbench2` in a new terminal. On Linux, include `~/.local/bin` in your `PATH`.

**Keep the checkout in place.** The launcher and terminal command use the build in that directory. Rebuild to pick up changes. If you move the checkout, rerun the installer.

## Configuration

Press **Ctrl+,** to open [`config.json`](config.example.json) in a text editor. Workbench creates it during installation or on first launch and preserves existing settings. Save valid JSON to apply changes immediately.

| Platform | Default location |
| --- | --- |
| Linux | `$XDG_CONFIG_HOME/workbench2/config.json`, falling back to `~/.config/workbench2/config.json` |
| Windows | `%APPDATA%\workbench2\config.json` |
| macOS | `~/Library/Application Support/workbench2/config.json` |

Workbench saves the window, pane layout and last folders in `layout.json` beside the default config. Set `WORKBENCH_CONFIG` to use a [custom configuration path](docs/usage.md#configuration).

## Build from source

Use [Blood 0.0.23](https://github.com/anomalyco/blood/releases/tag/v0.0.23) with its matching standard library, Clang 16+, GNU Make and pkg-config.

Install development packages for SDL 3.4+, SDL3_ttf, FFmpeg, Poppler GLib, Cairo, Pango, GLib/GIO and libarchive. Add librsvg for SVG previews.

### Linux

Linux also requires GIO Unix, Wayland and XCB. On Arch Linux or EndeavourOS, install the native dependencies with pacman.

```sh
sudo pacman -S --needed clang make pkgconf sdl3 sdl3_ttf ffmpeg poppler-glib cairo pango glib2 libarchive librsvg wayland libxcb
```

From the repository root, fetch the pinned Blood dependency, build and run Workbench.

```sh
blood pkg fetch
make -j8
./build/workbench
```

Run `make check` for tests and type checks.

### Windows and macOS

For Windows x64, run `./build-windows.sh` in WSL or on x86-64 Linux. It creates the app and portable ZIP in `build-windows/`. See the [Windows build guide](docs/windows.md#build-locally). The Windows build has been cross-compiled but still needs native testing. The macOS arm64 build is unverified.

## Licenses

- **Workbench** has no source code license specified in this repository.
- **JetBrains Mono** is bundled under the [SIL Open Font License 1.1](assets/OFL.txt).
- **Windows portable builds** include third-party license files in the archive’s `licenses/` directory.
