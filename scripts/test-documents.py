"""Exercise document tiles through Workbench's normal UI and script bridge."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def main():
    app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        files = root / "boards"
        files.mkdir()
        env = dict(os.environ, WORKBENCH_CONFIG=str(root / "config.json"), SDL_AUDIO_DRIVER="dummy")
        env.setdefault("SDL_VIDEO_DRIVER", "dummy")
        with subprocess.Popen([app, "--script", "-"], env=env, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True, encoding="utf-8") as proc:
            def run(*lines, error=False):
                print(*lines, "wait", "state", sep="\n", file=proc.stdin, flush=True)
                state = json.loads(proc.stdout.readline())
                assert bool(state["error"]) == error, state
                return state

            def focused(state):
                return state["panes"][state["focus"] - 1]

            try:
                s = run("layout 1", f"cd {files}", "wait", "key Ctrl+G")
                assert len(s["panes"]) == 2 and focused(s)["document"] == "canvas", s
                s = run("close", "click 15 12")
                assert s["choices"][:2] == ["New canvas", "New Markdown note"]
                s = run("click 90 80")
                assert len(s["panes"]) == 2 and focused(s)["document"] == "canvas", s
                s = run("down 580 150", "motion 615 185", "up 650 160")
                assert focused(s)["modified"], s
                s = run("key Ctrl+Z")
                assert not focused(s)["modified"], s
                s = run("key R", "down 580 150", "motion 750 240", "up 750 240",
                        "key V", "click 640 180", "key R", "text Router", "key Enter", "key Escape",
                        "key A", "down 750 190", "up 845 190",
                        "key T", "click 775 150", "text API", "key Enter",
                        "wheel 710 330 100", "wheel 710 330 100", "key 0", "key Ctrl+S")
                assert s["mode"] == "save-as" and focused(s)["modified"], s
                s = run("text Design.wbc", "key Enter")
                board = files / "Design.wbc"
                assert board.read_bytes()[:4] == b"WBC1" and not focused(s)["modified"]
                assert b"Router" in board.read_bytes()
                # Drag from the canvas margin across all three fitted objects.
                s = run("key V", "down 480 92", "motion 950 505", "up 1100 675")
                assert not focused(s)["modified"]
                s = run("key Ctrl+D", "save")
                assert struct.unpack_from("<I", board.read_bytes(), 4)[0] == 6, s
                s = run("key Ctrl+Z", "save")
                assert struct.unpack_from("<I", board.read_bytes(), 4)[0] == 3, s
                s = run("export diagram.png")
                img = files / "diagram.png"
                original = img.read_bytes()
                assert original[:8] == b"\x89PNG\r\n\x1a\n"
                assert max(struct.unpack(">II", original[16:24])) >= 1024
                run("export diagram.png", error=True)
                assert img.read_bytes() == original
                assert original[25] == 2
                s = run("recover", "key Ctrl+Shift+E")
                assert s["choices"] == ["Export", "Transparent"] and s["choice"] == 0, s
                s = run("text clear.png", "key Tab", "key Enter")
                assert not s["mode"] and (files / "clear.png").read_bytes()[25] == 6, s
                run("export-transparent scripted.png")
                assert (files / "scripted.png").read_bytes() == (files / "clear.png").read_bytes()
                s = run("recover", "focus 1", "select diagram.png", "copy", "focus 2", "key Ctrl+V")
                assert focused(s)["modified"], s
                before = board.stat().st_size
                s = run("key Ctrl+S")
                assert board.stat().st_size > before + 200 and not focused(s)["modified"], s
                # Clear from a drawing tool, with Ctrl released or still held.
                complete = board.read_bytes()
                for delete in ("Delete", "Ctrl+Delete"):
                    s = run("key P", "key Ctrl+A", f"key {delete}", "key Ctrl+S")
                    assert board.read_bytes() == b"WBC1" + struct.pack("<I", 0), s
                    s = run("key Ctrl+Z", "key Ctrl+S")
                    assert board.read_bytes() == complete, s
                s = run("close", "wait", "select Design.wbc", "preview on")
                assert s["preview"] == "image", s
                s = run("preview off", "open", "wait", "export reopened.png")
                bounds = [p["bounds"] for p in s["panes"]]
                s = run("key F11")
                assert s["expanded"] and focused(s)["bounds"] == [0, 0, 1120, 720], s
                s = run("key F11")
                assert not s["expanded"] and [p["bounds"] for p in s["panes"]] == bounds, s
                assert (files / "reopened.png").is_file()
                s = run("key Ctrl+M",
                        "text # Architecture", "key Enter", "text ![diagram](diagram.png)",
                        "key Enter", "text ```python", "key Enter", "text return 42", "key Enter", "text ```")
                assert len(s["panes"]) == 3 and focused(s)["document"] == "markdown", s
                assert focused(s)["modified"] and not s["panes"][0]["filter"]
                s = run("close")
                assert s["mode"] == "unsaved" and s["choices"] == ["Save", "Discard", "Cancel"], s
                s = run("key Escape", "key Ctrl+S", "text Note", "key Enter")
                note = files / "Note.md"
                assert note.read_text() == "# Architecture\n![diagram](diagram.png)\n```python\nreturn 42\n```"
                assert not focused(s)["modified"]
                s = run("swap 1", "dock 2 bottom", "balance", "key Ctrl+Tab")
                assert focused(s)["document"] != "markdown"
                md = next(i + 1 for i, p in enumerate(s["panes"]) if p["document"] == "markdown")
                s = run(f"focus {md}", "key Ctrl+End", "text !", "key Ctrl+Z")
                assert not focused(s)["modified"]
                note.write_text("Changed elsewhere\n")
                s = run("text ?", "save", error=True)
                assert note.read_text() == "Changed elsewhere\n" and focused(s)["modified"]
                s = run("recover", "close", "key Right", "key Enter")
                assert len(s["panes"]) == 2 and all(p["document"] != "markdown" for p in s["panes"])
                # Middle-clicking a title bar closes any pane and discards edits.
                count = len(s["panes"])
                s = run("canvas", "wait")
                x, y, w, h = focused(s)["bounds"]
                s = run("key R", f"down {x + w // 2} {y + h // 2}", f"up {x + w // 2 + 40} {y + h // 2 + 40}")
                assert focused(s)["modified"] and len(s["panes"]) == count + 1, s
                s = run(f"middle {x + w // 2} {y + h // 2}")
                assert len(s["panes"]) == count + 1, s
                s = run(f"middle {x + 60} {y + 12}")
                assert len(s["panes"]) == count and s["mode"] == "", s
                saved = note.read_text()
                s = run("markdown Note.md", "wait", "key Ctrl+End", "text lost")
                x, y, w, h = focused(s)["bounds"]
                assert focused(s)["modified"] and len(s["panes"]) == count + 1, s
                s = run(f"middle {x + 60} {y + 12}")
                assert len(s["panes"]) == count and s["mode"] == "" and note.read_text() == saved, s
                files_pane = next(i + 1 for i, p in enumerate(s["panes"]) if not p["document"])
                s = run(f"focus {files_pane}", "split right", "wait")
                kept = focused(s)["bounds"]
                other = next(p["bounds"] for p in s["panes"] if not p["document"] and p["bounds"] != kept)
                assert len(s["panes"]) == count + 1, s
                s = run(f"middle {other[0] + 60} {other[1] + 12}")
                assert len(s["panes"]) == count and not focused(s)["document"], s
                s = run("preview on", "wait")
                x, y, w, h = s["previewBounds"]
                s = run(f"middle {x + 60} {y + 12}")
                assert s["preview"] == "off" and len(s["panes"]) == count, s
                s = run("markdown Note.md", "wait", "key Ctrl+End", "text café 👩‍💻", "close", "key Enter")
                assert len(s["panes"]) == 2 and note.read_text() == "Changed elsewhere\ncafé 👩‍💻", s
                browser = next(i + 1 for i, p in enumerate(s["panes"]) if not p["document"])
                s = run(f"focus {browser}", "select diagram.png", "copy", "select Note.md", "open", "wait", "key Ctrl+End",
                        "key Enter", "key Ctrl+V", "save-as Linked.md")
                assert "![diagram.png](diagram.png)" in (files / "Linked.md").read_text(), s
                run("close")
                run("canvas Note.md", error=True)
                s = run("recover")
                assert len(s["panes"]) == 2
                # Editing and docking arbitrary text must not affect the file pane.
                (files / "scratch.txt").write_bytes(b"")
                browser = next(i + 1 for i, p in enumerate(s["panes"]) if not p["document"])
                s = run(f"focus {browser}", "refresh", "wait", "select scratch.txt", "edit-document")
                assert focused(s)["filename"].endswith("scratch.txt")
                s = run("text Draft", "key Ctrl+Shift+S", "text scratch copy", "key Enter")
                assert (files / "scratch copy.txt").read_bytes() == b"Draft"
                assert not (files / "scratch.txt").read_bytes()
                assert not focused(s)["modified"]
                print("ok   canvas, Markdown, clipboard, shortcuts, tiling, save protection and reopen")
            finally:
                if proc.poll() is None:
                    print("quit", file=proc.stdin, flush=True)
                    proc.wait(timeout=10)
            assert proc.returncode == 0
        remembered_style(app, files, env)


def remembered_style(app, files, env):
    """New canvases start with the style chosen last, also after a restart."""
    layout = Path(env["WORKBENCH_CONFIG"] + ".layout.json")

    def launch(*lines):
        script = "\n".join(["layout 1", f"cd {files}", "wait", *lines, "wait", "state", "quit"])
        out = subprocess.run([app, "--script", "-"], env=env, input=script + "\n", timeout=20,
                             capture_output=True, text=True, encoding="utf-8", check=True).stdout
        state = json.loads(out.splitlines()[-1])
        assert not state["error"], state
        return state["panes"][state["focus"] - 1]

    def board(name):
        data = (files / name).read_bytes()
        count, _, color, weight = struct.unpack_from("<IIId", data, 4)
        assert count == 1, data
        return color, weight, data

    pane = launch("canvas")
    assert not pane["modified"]
    x, y, w, h = pane["bounds"]
    assert w > 450
    # Thirteen 30px buttons with an 8px gap before the styles, 28px below the
    # title bar's top. Menus open centered under their button in 26px cells.
    left = x + (w - 13 * 30 - 8) // 2 + 8

    def choose(column, cells, cell):
        button = left + 30 * column + 15
        return [f"click {button} {y + 28 + 18}",
                f"click {button - cells * 13 + cell * 26 + 13} {y + 28 + 36 + 18}"]

    stroke = [f"down {x + 100} {y + 200}", f"motion {x + 140} {y + 240}", f"up {x + 180} {y + 200}"]
    launch("canvas", *stroke, "save-as default.wbc")
    color, weight, data = board("default.wbc")
    assert (color, weight) == (0xE9EDF9, 5)
    launch("canvas", *choose(8, 4, 3), *choose(11, 9, 1), *choose(12, 10, 4))
    assert json.loads(layout.read_text())["canvas"] == "4 #8BB4FF #9BDA91", layout.read_text()
    pane = launch("canvas")
    assert not pane["modified"]
    launch("canvas", *stroke, "save-as styled.wbc")
    color, weight, data = board("styled.wbc")
    assert (color, weight, data[-4:]) == (0x8BB4FF, 10, struct.pack("<I", 0xFF9BDA91))
    # An opened board keeps its own background.
    before = (files / "default.wbc").read_bytes()
    launch("canvas default.wbc", "wait", "save-as copy.wbc")
    assert (files / "copy.wbc").read_bytes() == before
    print("ok   canvas style across restarts")


if __name__ == "__main__":
    main()
