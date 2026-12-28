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
                s = run("layout 1", f"cd {files}", "wait", "click 15 12")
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
                s = run("key Ctrl+Shift+P", "text New Markdown", "key Enter",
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


if __name__ == "__main__":
    main()
