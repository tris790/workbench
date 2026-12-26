#!/usr/bin/env python3
"""Run after make. Uses SDL's private dummy clipboard and disposable files."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from PIL import Image


app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
emoji = "👩🏽‍💻"
accent = "e\u0301"


def run(root, commands, *, allow_conflict=False):
    script = root / "操作.wb"
    script.write_text(commands + "\nquit\n", encoding="utf-8-sig")
    env = dict(os.environ, WORKBENCH_CONFIG=str(root / "設定.json"), SDL_VIDEO_DRIVER="dummy",
               SDL_AUDIO_DRIVER="dummy", SDL_RENDER_DRIVER="software", LC_ALL="C")
    result = subprocess.run([app, "--script", script], cwd=root, env=env, timeout=30, stdout=subprocess.PIPE)
    replies = [json.loads(line) for line in result.stdout.splitlines()]
    if allow_conflict and result.returncode == 1:
        assert "conflicting filenames" in replies[-1]["error"], replies
        return replies
    for state in replies:
        if isinstance(state, dict):
            assert not state["error"] and not state["panes"][0]["error"], state
    assert result.returncode == 0, result
    return replies


def line(image, state, row):
    # Sample the text area, excluding the scrollbar and the title.
    left, top, width, height = state["previewBounds"]
    top += 28 + 9
    if row < 0:
        row += (height - 28 - 18) // 22
    return [image.getpixel((x, y)) for y in range(top + row * 22, top + (row + 1) * 22)
            for x in range(left + 10, left + width - 9)]


def check(root):
    folder = root / "資料 🐈"
    folder.mkdir()
    name = f"café-{emoji}.txt"
    other = f"caf{accent}-{emoji}.txt"
    # Exactly 16 cells at the requested preview width. Automatic breaks must
    # give the same pixels as explicit ones, including at a double-width glyph.
    row = "a" * 13 + accent + emoji
    wide = "a" * 15
    preview = f"{row}Z\r\n{row}\nZ\u2028{wide}{emoji}界\n{wide}\n{emoji}界\nשלום العربية हिन्दी"
    (folder / name).write_text(preview, encoding="utf-8-sig")
    (folder / other).write_text("second", encoding="utf-8")
    (folder / "Ж2").touch()
    (folder / "ж10").touch()
    (folder / "Я").touch()
    for label, tail in [("complete", b""), ("partial", b"\xf0\x9f")]:
        end = "\n界".encode() + tail
        (folder / label).write_bytes(b"\n" * (65536 - len(end)) + end + b"\x8c\x8d")
    config = {"layout": 1, "preview": True, "previewWidth": 180,
              "places": [{"name": "Café 東京", "path": str(folder)}],
              "actions": [{"name": "Café Δ", "executable": "unused"}]}
    (root / "設定.json").write_text(json.dumps(config, ensure_ascii=False), encoding="utf-8-sig")
    place, entries, palette, matches, selected, pasted, clicked, edited, final = run(root, f"""wait
places Caf{accent}
wait
state
key Enter
wait
list
palette Caf{accent}
state
key Escape
filter CAFÉ
wait
list
filter
wait
select {name}
wait
state
capture {root}/文字.png
select complete
wait
wheel 1080 140 -30000
capture {root}/complete.png
select partial
wait
wheel 1080 140 -30000
capture {root}/partial.png
select {other}
copy-path
wait
key Ctrl+L
key Ctrl+V
state
key Ctrl+A
text X{emoji}{accent}Y
click 67 14
text !
state
key Backspace
key Backspace
state
key Escape
key F2
key Ctrl+A
text 東京 🦊.txt
key Enter
wait
select 東京 🦊.txt
compress
wait
select 東京 🦊.txt.zip
wait
decompress
wait
state""")
    assert "Café 東京" in place["choices"] and "Café Δ" in palette["choices"]
    assert [e["name"] for e in entries if e["name"][0] in "ЖжЯ"] == ["Ж2", "ж10", "Я"]
    assert {e["name"] for e in matches} == {name, other}
    assert selected["preview"] == "text" and selected["panes"][0]["cursor"] == name
    assert pasted["edit"] == str(folder / other)
    assert clicked["edit"] == f"X{emoji}!{accent}Y" and edited["edit"] == f"X{accent}Y"
    assert (folder / name).exists() and not (folder / other).exists()
    assert final["preview"] == "archive"
    archive = folder / "東京 🦊.txt.zip"
    with zipfile.ZipFile(archive) as z:
        assert z.getinfo("東京 🦊.txt").flag_bits & 0x800
        assert z.read("東京 🦊.txt") == b"second"
    assert (folder / (archive.name + ".extracted") / "東京 🦊.txt").read_bytes() == b"second"

    with Image.open(root / "文字.png") as image:
        for i in (0, 1, 4, 5):
            pixels = line(image, selected, i)
            assert len(set(pixels)) > 1 and pixels == line(image, selected, i + 2), i
    with Image.open(root / "complete.png") as complete, Image.open(root / "partial.png") as partial:
        # A complete final scalar survives, and an incomplete one is dropped.
        pixels = line(complete, selected, -2)
        assert len(set(pixels)) > 1 and pixels == line(partial, selected, -2)

    # UTF-16 with a BOM renders the same content. Malformed UTF-8 in text
    # is repaired for display, while a file with a NUL still uses hex view.
    (folder / "utf16").write_text(preview, encoding="utf-16")
    (folder / "malformed").write_bytes(b"bad \xff text")
    (folder / "binary").write_bytes(b"\x00\xff")
    states = run(root, f"""wait
open {folder}
wait
select utf16
wait
state
capture {root}/utf16.png
select malformed
wait
state
select binary
wait
state""")
    assert [s["preview"] for s in states] == ["text", "text", "binary"]
    with Image.open(root / "文字.png") as image, Image.open(root / "utf16.png") as converted:
        assert line(image, selected, 0) == line(converted, states[0], 0)

    # On a right-to-left run, clicking the left edge inserts at the end.
    left, right = run(root, """wait
key Ctrl+L
key Ctrl+A
text אב
click 42 14
text !
state
key Ctrl+A
text אב
click 60 14
text !
state""")
    assert left["edit"] == "אב!" and right["edit"] == "!אב"

    # Some archive readers normalize the headers. Two different files
    # must survive intact or fail together, even if one is empty.
    with zipfile.ZipFile(folder / "both.zip", "w") as z:
        z.writestr("é", "one")
        z.writestr(accent, "")
    result, = run(root, f"""wait
open {folder}
wait
select both.zip
decompress
wait
state""", allow_conflict=True)
    extracted = folder / "both.zip.extracted"
    if result["error"]:
        assert not extracted.exists() and not list(folder.glob(".workbench2-*"))
    else:
        assert (extracted / "é").read_bytes() == b"one" and (extracted / accent).read_bytes() == b""


with tempfile.TemporaryDirectory() as directory:
    check(Path(directory))
print("Unicode checks passed")
