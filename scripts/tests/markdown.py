#!/usr/bin/env python3
"""Exercise the real editor and live preview with disposable local files."""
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
    assert [p["modified"] for p in panes] == [False, True, False, False], panes
    assert (root / "result.md").read_bytes() == (root / "roundtrip.md").read_bytes() == data + b"X"
    x, y, w, h = panes[0]["bounds"]
    for name in ("split.png", "read.png"):
        with Image.open(root / name) as image:
            view = image.crop((x, y + 62, x + w, y + h)).convert("RGB")
            pixels = {rgb: count for count, rgb in view.getcolors(w * h)}
            assert pixels.get(color, 0) == 115 * 42, name
            for token in ((198, 160, 255), (151, 213, 170), (240, 176, 129)):
                assert pixels.get(token, 0) > 0, (name, token)
