# Using Workbench

## Navigation

Type a few letters to narrow the active pane. The first match is selected. For example, type `fld1` and press Enter on `folder1`. The filter becomes `folder1/`. Type again to search inside. Deleting `/folder2/bla` from `folder1/folder2/bla` shows the contents of `folder1`. Escape closes the filter and stays in the folder it reached, with the same entry highlighted. Alt+Left returns to the previous folder. Ctrl+Enter also keeps the current search folder. If the filter never left the original folder, or its folder cannot be read, Escape restores the pre-search selection and scroll position. Erasing the whole filter always does. Only immediate children are matched. Both `./` and `../` move up in the filter. Use `/` for the filesystem root and `~/` for home.

Press **Ctrl+F** to search every folder below the current one. The filter bar turns yellow and shows a folder tree icon. Results appear while the search runs, as paths relative to the folder, with the best match first and file names ranked above folder names. Separate terms with spaces to require all of them, so `src main` finds `src/app/main.c`. Enter opens a folder, or goes to the folder of a file and selects it. Double-click a file to open it directly. Press Ctrl+F again to filter only the current folder with the same text. Escape, or Backspace in an empty bar, closes the search.

Nested search follows the hidden files setting and never enters symbolic links. It lists the folders named in `searchSkip` in the config without looking inside them. The default is `[".git", "node_modules"]`. Results show the best 4,096 matches, so Ctrl+A selects at most those. Press F5 to pick up files created since the search started. Phone storage cannot be searched.

| Action | Controls |
| --- | --- |
| Find commands and settings | F1, Ctrl+Shift+P or right-click the path |
| Undo and redo | Ctrl+Z undoes. Ctrl+Shift+Z or Ctrl+Y redoes. On macOS use Command+Z and Command+Shift+Z |
| Quick navigation | Click the button left of a pane's path or press Alt+P. Type to filter, then press Enter. Escape closes the popup |
| Switch panes or browse devices | Tab, Shift+Tab, Alt+D |
| Jump to a folder | Click its name in the path bar |
| Read a long name | Rest the pointer on an abbreviated file or folder to see its full name |
| New canvas or Markdown note | Ctrl+G for a canvas, Ctrl+M for a note |
| Search nested folders | Ctrl+F. Press it again to return to the normal filter |
| Edit path | Click a slash or empty space in the path bar, or press Ctrl+L in a file pane. Enter navigates and Escape cancels |
| Navigate | Backspace or Alt+Up, Alt+Left/Right, Alt+Home, F5 |
| Select | Arrows, Home, End, Page Up/Down, Shift range, Ctrl-click, Ctrl+A |
| Open | Enter or double-click. Boards and Markdown notes open in Workbench. Other files use their associated application |
| Change layout | Alt+1 through Alt+4, Alt+R to split right, Alt+B to split below, Alt+W or a middle-click on the path bar to close, Alt+S to swap |
| Arrange | Alt-drag a file pane or the preview, or drag a path. Drop on another pane's center to swap or an edge to dock. Escape cancels |
| Resize | Drag a divider to resize or double-click it to balance |
| Preview | Space, or use the palette while filtering. Drag its divider to resize. Middle-click its title bar to hide it. Hiding the preview preserves its position |
| Inspect an image | Wheel over the preview from 1% to 2000%, drag to pan, double-click to fit. Ctrl+1 gives actual size |
| Play media | Click the preview or press Ctrl+Space. Hover over the progress bar to see the target time. Click to seek or drag and release to jump. Escape cancels a drag. Left/Right seek when the preview has focus |
| File actions | Right-click or Shift+F10, F2 rename, Ctrl+Shift+N new folder, Ctrl+C/X/V copy, cut and paste, Ctrl+Shift+C copy path |
| Context menu icons | Open a terminal, open a file or folder in the editor, or compress to ZIP. [WSL shortcuts](windows.md#optional-wsl-integration) use Windows Terminal and host VS Code. A single archive shows Decompress instead and extracts into a new `.extracted` folder beside it |
| Remove | Delete uses trash when available. On Linux, it immediately deletes permanently if trash is unsupported. Shift+Delete requires confirmation for permanent removal |
| Toggle hidden files | Ctrl+. |
| Stop a job | Ctrl+Shift+. |
| Edit configuration | Ctrl+, |

Right-click a folder and choose **Editor** to open it in your configured editor. Right-click empty space or list padding to open the pane’s current directory. The editor must support opening folders. If your older local `edit-file` action has `"targets": ["file"]`, remove that field to use the new defaults.

The Terminal and Editor buttons use installed application icons when available. On Linux, Workbench checks a supported `TERMINAL` executable name and KDE’s terminal preference before looking for a terminal launcher. Generic icons cover missing artwork.

## Undo and redo

The shortcuts apply to the focused field, filter, canvas or Markdown note. Undo restores the previous text and selection. If undo hides the filter, redo brings it back. While editing a canvas label, undo and redo stay within the label. Press Enter to finish and make the whole label edit one step on the board.

File panes share a history for this session. Press **Ctrl+Z** in a file list to reverse a creation, rename, move, paste or drag-copy. A batch counts as one step. The command palette also offers **Undo** and **Redo**. A new file operation clears file redo. Navigating between folders leaves file history intact.

Undo only removes a created file or folder if it's still empty. Undoing a copy requires Trash. For copied folders, Workbench checks the contents against the original first. A conflicting name stops the operation so you can resolve the conflict and try again.

On Linux and macOS, Workbench can also restore trashed items and reverse ZIP creation and extraction when it can track the item in Trash. Permanent deletion, emptying Trash, transfers to or from phones and untracked removals clear file history. Workbench keeps up to 64 batches within a memory limit. A batch too large to track also clears history.

## Canvas and Markdown

Press **Ctrl+G** for a new canvas or **Ctrl+M** for a new Markdown note. Both are also in quick navigation (the button left of a folder path, or **Alt+P**) and in **F1** or **Ctrl+Shift+P**. A new document starts in that folder. Open several at once to keep notes beside a board.

Drag a title bar to dock or swap a document, or Alt-drag anywhere in it. **F11** or a double-click on the title toggles between a maximized document and the previous arrangement. Use Ctrl+Tab and Ctrl+Shift+Tab to move between panes while editing. Close a document with ×, Alt+W or Ctrl+W. Middle-click its title bar to close it immediately without saving.

**Ctrl+S** saves. The first save accepts a filename, a relative path or a full path. **Ctrl+Shift+S** saves a new copy. A dot beside the title marks changes. Workbench asks before discarding edits unless you middle-click the title bar, checks for changes on disk and requires a new filename for Save As and exports. You can keep editing while a save runs. The file layout is restored on restart. Open saved documents again from the file list.

### Drawing

Drawing tools stay active after each stroke, shape or label. Press **V** to switch to selection.

| Action | Controls |
| --- | --- |
| Draw | The pen is active by default. Press P for pen, R for rectangle, O for ellipse, L for line, A for arrow. Hold Shift to constrain geometry. Pen strokes are smoothed when you release, so they stay clean at any zoom |
| Connect shapes | Press A and approach a rectangle, ellipse, label or image. Drag between the blue points. A teal point means the arrow will snap there. Either end can be left free |
| Reconnect | Press V and select the arrow. Drag either end to another point or into empty space to detach it. Moving the arrow alone by its shaft detaches both ends |
| Label a shape | Select one rectangle or ellipse and type. The text stays centered and moves with the shape. Press Enter to finish or Shift+Enter to add a line |
| Edit a label | Double-click with the selection or text tool to select the entire label for replacement. Press Enter on a selected shape to append instead. Ctrl+A selects all text while editing. Escape cancels the edit |
| Change text color | Pick a color from the dot's menu while editing to recolor the entire label and keep typing. Shift-click a color to recolor text across selected objects while keeping their outlines and fills |
| Standalone text | Press T with no shape selected, then click to type. Double-click existing text to select it all |
| Change color | Click the dot in the toolbar, which shows the current color, and pick from its menu. The rainbow dot opens a color picker. Drag in it to mix a color, which applies on release. Click the canvas or press Escape to close the menu |
| Change stroke width | Click the line in the toolbar, which shows the current width, and pick one of four from its menu. It applies to the selection and to whatever you draw next. The third is the default. New canvases start with the last width, color and background you chose. Opened boards keep their own background |
| Set the background | Click the square beside the dot. It offers the same colors and starts out transparent (checkered). The background is saved with the board and can be undone |
| Change appearance | Click the fill button to fill shapes. Click the droplet, which shows the current opacity, and pick 100%, 75%, 50% or 25% from its menu. It applies to whole selected objects, including images, and to whatever you draw next. F toggles fill and D cycles opacity when no single rectangle or ellipse is selected |
| Select | Press V and drag from empty space. The blue rectangle highlights objects it crosses. Click for one object or press Ctrl+A for all |
| Adjust selection | Shift or Ctrl while clicking toggles an object. Hold either when starting another rectangle to add objects. Escape cancels a drag or clears the selection |
| Cut out part of an image | Press S and click around the part you want. Three dots make a triangle and more dots follow the shape as closely as you like. A faint line previews each click. Click beside a finished side to stretch it, or drag any dot or side to adjust it. Then drag from inside the shape to pull the part out as its own image. Press Enter or click the large first dot to split in place, Delete to leave a hole, or Ctrl+C to copy the part without splitting. Ctrl+Z or Backspace removes the newest dot, and after a cut Ctrl+Z restores the image in one step. Other objects are picked only when wholly inside and are never split |
| Edit together | Drag any selected object to move the selection or any corner handle to resize. The opposite corner stays in place. Images keep their proportions unless you hold Shift. A line resizes from either end. Very small selections show only the bottom-right handle. Color, fill, stroke width and opacity apply to compatible objects. Delete removes the selection and Ctrl+D duplicates it |
| Clear the canvas | Press Ctrl+A, then Delete. You can keep Ctrl held. Ctrl+Z restores everything in one step |
| Navigate | Wheel over a point to zoom. Hold Space and drag, use the middle button or press H for the hand. Press 0 to fit or 1 for actual size |
| Reuse | Ctrl+C copies, Ctrl+X cuts and Ctrl+V pastes. A canvas receives editable objects. Browsers, chats and image editors receive a PNG of just the selection |

With one rectangle or ellipse selected, typing adds to its label. Press Escape to deselect it before using single-key tool shortcuts.

Connected arrows follow shapes as you move or resize them. When copying or duplicating a diagram, include the shapes and arrows together to keep their connections. Deleting a shape leaves the arrow in place with that end free.

Paste a clipboard image or copy one image file from a Workbench file pane and paste into the board. You can also drag an image onto the canvas. Boards use the **.wbc** format and store images and connections. Press Space with a board selected in the file list to preview it. Open it to continue editing.

Use **Export PNG** or **Ctrl+Shift+E** to save the whole drawing without the grid or controls. It uses the canvas background, or a dark one while that is transparent. Choose **Transparent** in the dialog (Tab, then Enter) to leave the background out, or run **Export canvas with transparent background** from the command palette. The export fits the longest content edge to 1,024–4,096 pixels and adds a 32-pixel margin. Vector strokes and labels redraw at the current scale, from 0.000001× to 1 billion×. Raster images retain their own resolution. Boards support up to 256 MiB, 100,000 objects, 16 megapixels per image and 64 megapixels of images in total.

### Notes

Open a `.md`, `.markdown` or `.mdown` file to edit it. To edit a different text file, select it and run **Edit in Markdown editor** from the command palette. Use **Open externally** on a Markdown file to use the system association.

**Split** shows the source and live preview side by side or stacked in a narrow tile. Scrolling the source moves the preview with it. Scroll the preview independently to inspect another section. **Ctrl+E** cycles Edit, Split and Read. **Ctrl+Shift+V** toggles Read. Tab indents, Shift+Tab outdents, Ctrl+B and Ctrl+I format text, and Ctrl+K inserts a link.

Edit several places at once with the VS Code shortcuts:

| Action | Keys |
| --- | --- |
| Select the word, then add its next match | Ctrl+D. Repeat to add more. It wraps around at the end of the note |
| Select every match | Ctrl+Shift+L |
| Select the line, then extend by one line | Ctrl+L |
| Return to one cursor | Escape or a click |

Starting without a selection matches whole words. Select text first to match it inside words too. Case always matters. Typing, deleting, moving, formatting and pasting apply at every cursor, and one undo reverses the whole edit. Text copied from several cursors pastes back one piece per cursor when the counts match. The title bar shows how many cursors are active, up to 10,000.

The preview handles common Markdown including headings, lists, quotes, emphasis, inline code and fenced code blocks. Give a fence a language name such as `python` for language-aware token coloring. The preview pane renders Markdown files the same way and colors source files with the same rules, including JavaScript, TypeScript, C#, Go, C, C++, Rust, HTML, CSS, Python, Java, shell, JSON, YAML and SQL. It shows the first 64 KiB of a file. Type `![Diagram](diagram.png)`, paste a copied Workbench image file or drop one into a note. Relative image links resolve from the saved note’s folder. Notes reference local images and do not download remote content. The UTF-8 editor preserves a leading BOM and existing CRLF line endings and supports up to 16 MiB or one million lines.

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

Workbench saves the folder of each pane, the normal window size, pane order, split sizes, focus, preview placement and visibility, and the last canvas stroke width, color and background to `layout.json` beside the config. With `WORKBENCH_CONFIG`, it appends `.layout.json` to the specified filename. Workbench centers the window at startup where supported. On native Wayland the compositor controls initial placement. Window resizing is saved after 400 ms of inactivity or on exit. Each pane reopens in its last folder, or in your home folder if that one is unavailable. A folder passed on the command line, such as `workbench2 .`, opens in the first pane instead. Filters and selection start fresh. Choose a layout preset to reset the splits, or remove the layout file while Workbench is closed to restore the configured defaults.

Press **Ctrl+,** or choose **Open config.json in text editor** from the command palette. Set `WORKBENCH_CONFIG` to use a different config file.

```json
{
  "editor": "",
  "editorArguments": [],
  "terminal": "",
  "terminalArguments": [],
  "layout": 2,
  "start": "",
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

### Editor and terminal

Set `editor` and `terminal` to an executable name or path, without arguments. Empty values choose a default.

| Platform | Default editor | Default terminal |
| --- | --- | --- |
| Linux | The desktop plain-text handler | `TERMINAL`, the KDE preference, then a known terminal |
| Windows | VS Code when installed, otherwise Notepad | A new tab in the most recent Windows Terminal window, otherwise Windows PowerShell |
| macOS | TextEdit | Terminal |

`editorArguments` and `terminalArguments` hold one argument per entry. They apply only when the matching program is set.

```json
{
  "editor": "code",
  "editorArguments": ["--reuse-window"],
  "terminal": "wt.exe",
  "terminalArguments": ["--profile", "Ubuntu"]
}
```

Workbench adds the file or folder after the editor arguments. Put `"{path}"` in the list to choose its position. The editor also opens `config.json`.

A terminal starts in the selected folder or the pane directory. Workbench adds the folder option of Windows Terminal and common Linux terminals, followed by your arguments. Other terminals start with that working directory. On macOS use an app name such as `iTerm`. Include `"{path}"` or `"{dir}"` to replace the built-in arguments entirely. For example, `["-w", "new", "-d", "{path}"]` opens each Windows Terminal in its own window.

An `executable` on a quick action overrides these settings for that action. On Windows the default WSL shortcuts set their own.

### Layout, places and actions

Set `layout` to 1–4 for the matching pane preset. Set `previewWidth` to 0 for automatic sizing or specify a width in pixels for the default sidebar. A docked preview uses its split size until you choose a layout preset. Sort by `name`, `size`, `date` or `kind`. These preferences apply on startup and when their values change, so unrelated edits preserve your pane arrangement.

Set `start` to the folder where new panes open, such as `"~/repo"`. It applies to panes added by a layout preset (Alt+1 through Alt+4) or a split. Relative paths start at your home folder, and an unavailable folder falls back to home. Leave it empty to open new panes in the folder of the focused pane. Panes restored at startup keep their last folder.

The order of `places` sets the order in every pane. Home, Downloads, Pictures and Documents use the system locations by default. Add your own name and path to pin a folder. Relative paths start at your home folder. Use `"places": []` to hide pinned folders.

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

Run `WORKBENCH_CONFIG=$(mktemp -d)/config.json ./build/workbench --script docs/examples/browse.wb` or keep a process connected over stdin with `--script -`. The [command reference](automation.md) covers JSON responses, selection, jobs and preview control. [Architecture and measurements](../design/architecture.md) describes ownership, limits and benchmarks. Run `make check` for the focused Blood checks.
