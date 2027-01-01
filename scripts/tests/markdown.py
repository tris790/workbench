#!/usr/bin/env python3
"""Exercise the real editor, live preview and preview pane with disposable local files."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from PIL import Image


app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    config = root / "config.json"
    config.write_text('{"layout":1}', encoding="utf-8")
    color = (191, 70, 122)
    Image.new("RGB", (115, 42), color).save(root / "photo one.png")
    # The fence is intentionally below multiple ordinary lines. Incremental
    # syntax scans must cover all inserted lines, including on initial load.
    note = """# Design
- Diagram
- Example
```python
def render(page=42):
    print("hello") # output
```
![local](photo%20one.png)
"""
    data = note.replace("\n", "\r\n").encode("utf-8-sig")
    (root / "note.md").write_bytes(data)
    commands = """wait
markdown note.md
wait
state
capture split.png
key Ctrl+Shift+V
wait
capture read.png
key Ctrl+Shift+V
key Ctrl+End
text 👩🏽‍💻é
key Backspace
key Backspace
text X
key Ctrl+Z
key Ctrl+Y
state
save-as result.md
wait
state
key Ctrl+Home
key Ctrl+Shift+End
text replace all
key Ctrl+Z
state
save-as roundtrip.md
wait
key Ctrl+Home
key Ctrl+L
key Ctrl+Right
key Ctrl+Home
key Ctrl+Right
key Ctrl+D
text é
key Ctrl+Home
key Down
key Shift+Right
key Ctrl+D
state
text *
save-as cursors.md
wait
quit
"""
    script = root / "edit.wb"
    script.write_text(commands, encoding="utf-8")
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_RENDER_DRIVER="software",
               SDL_AUDIO_DRIVER="dummy", WORKBENCH_CONFIG=str(config))
    output = subprocess.check_output([app, "--script", script], cwd=root, env=env, timeout=15)
    states = [json.loads(line) for line in output.splitlines()]
    assert not any(s["error"] for s in states), states
    panes = [s["panes"][s["focus"] - 1] for s in states]
    assert [p["modified"] for p in panes] == [False, True, False, False, True], panes
    # Ctrl+L stays in the note, where the path bar would otherwise take it.
    assert not states[-1]["mode"] and panes[-1]["status"] == "2 cursors", states[-1]
    edited = (data + b"X").replace(b"Design", "é".encode()).replace(b"- ", b"* ")
    assert (root / "cursors.md").read_bytes() == edited
    assert (root / "result.md").read_bytes() == (root / "roundtrip.md").read_bytes() == data + b"X"
    x, y, w, h = panes[0]["bounds"]
    for name in ("split.png", "read.png"):
        with Image.open(root / name) as image:
            view = image.crop((x, y + 62, x + w, y + h)).convert("RGB")
            pixels = {rgb: count for count, rgb in view.getcolors(w * h)}
            assert pixels.get(color, 0) == 115 * 42, name
            for token in ((198, 160, 255), (151, 213, 170), (240, 176, 129)):
                assert pixels.get(token, 0) > 0, (name, token)

    # The preview pane renders notes with the same engine and lexer. The
    # keywords inside a multiline comment or string must keep its color.
    KEYWORD, STRING, COMMENT, NUMBER, BODY = (
        (198, 160, 255), (151, 213, 170), (132, 148, 175), (240, 176, 129), (213, 218, 239))
    PLAIN = (195, 205, 233)
    (root / "Empty.go").write_text("")
    samples = {
        "note.md": (None, {color, KEYWORD, STRING, NUMBER}),
        "a.js": ("/* x\nreturn 1\n*/", {COMMENT}),
        "a.ts": ("`x\nreturn 1\n`", {STRING}),
        "a.cs": ('@"x\\"', {STRING}),
        "a.go": ("`x\nreturn 1\n`", {STRING}),
        "a.cpp": ('R"x(\nreturn 1\n)x"', {STRING}),
        "a.c": ("/* x\nreturn 1\n*/", {COMMENT}),
        "a.h": ("#include <x.h>", {KEYWORD, STRING}),
        "a.rs": ('r#"x\nreturn "1"\n"#', {STRING}),
        "a.html": ("<!-- x\n<b>1</b>\n-->\n<script>\nlet\n</script>", {COMMENT, KEYWORD, BODY}),
        "a.css": ("/* x\ntop: 1px\n*/", {COMMENT}),
        "a.txt": ("return 1", {PLAIN}),
        "Empty.go": (None, {PLAIN}),
    }
    lines = ["preview on"]
    for name, (source, _) in samples.items():
        if source:
            (root / name).write_text(source, encoding="utf-8")
        lines += [f"select {name}", "wait", "state", f"capture {name}.png"]
    script.write_text("\n".join(["wait", *lines, "quit"]), encoding="utf-8")
    output = subprocess.check_output([app, "--script", script], cwd=root, env=env, timeout=30)
    states = [json.loads(line) for line in output.splitlines()]
    tokens = {KEYWORD, STRING, COMMENT, NUMBER, BODY, PLAIN}
    for state, (name, (_, expected)) in zip(states, samples.items(), strict=True):
        assert state["preview"] == "text" and not state["error"], state
        x, y, w, h = state["previewBounds"]
        with Image.open(root / f"{name}.png") as image:
            view = image.crop((x, y + 28, x + w, y + h)).convert("RGB")
            pixels = {rgb for _, rgb in view.getcolors(w * h)}
        assert expected <= pixels, (name, expected - pixels)
        if name != "note.md":
            assert pixels & tokens == expected, (name, pixels & tokens)
