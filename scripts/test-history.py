"""Exercise shortcuts, focus and file history in a disposable Linux session."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    if sys.platform != "linux":
        raise SystemExit("This test requires an isolated freedesktop Trash")
    app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, dst = root / "src", root / "dst"
        src.mkdir()
        dst.mkdir()
        data = root / "data"
        data.mkdir()
        env = dict(os.environ, HOME=tmp, XDG_DATA_HOME=str(data), GIO_USE_VFS="local",
                   DBUS_SESSION_BUS_ADDRESS=f"unix:path={root}/no-bus",
                   WORKBENCH_CONFIG=str(root / "config.json"), SDL_AUDIO_DRIVER="dummy")
        env.setdefault("SDL_VIDEO_DRIVER", "dummy")
        with subprocess.Popen([app, "--script", "-"], cwd=src, env=env, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, encoding="utf-8") as proc:
            def run(*lines, error=False):
                print(*lines, "wait", "state", sep="\n", file=proc.stdin, flush=True)
                result = json.loads(proc.stdout.readline())
                assert bool(result["error"]) == error, (lines, result)
                return result

            def current(*lines):
                state = run(*lines)
                return state["panes"][state["focus"] - 1]

            undo, redo, again = "key Ctrl+Z", "key Ctrl+Shift+Z", "key Ctrl+Y"
            try:
                s = run("layout 2", "focus 2", f"cd {dst}", "focus 1", f"cd {src}", "wait", undo)
                assert s["message"] == "Nothing to undo"
                run("new-file α.txt")
                assert run("key F2", "text beta", undo)["edit"] == "α.txt"
                assert run(again)["edit"] == "beta"
                run("key Enter")
                assert current(undo)["cursor"] == "α.txt"
                run("palette Undo", "key Enter")
                assert not list(src.iterdir())
                assert current(redo)["cursor"] == "α.txt"
                assert current(again)["cursor"] == "beta"
                assert run("key Ctrl+L", "text temporary", undo)["edit"] == str(src)
                assert run(redo)["edit"] == "temporary"
                assert run("key Escape", "key F1", "text undo", undo)["edit"] == ""
                assert run(again)["choices"][0] == "Undo"
                assert current("key Escape", "text be", "text ta", undo)["filter"] == "be"
                assert not current(undo, undo)["filter"] and (src / "beta").exists()
                assert current("key Ctrl+Left Ctrl", "key Ctrl+Shift+Left Shift", redo)["filter"] == "be"
                assert current(again)["filter"] == "beta"
                run("key Escape", "mkdir nested", "wait", "text nes", "wait", "key Enter")
                assert current(undo)["filter"] == "nes"
                assert current(redo)["path"] == str(src / "nested")
                # Escape stays in the folder the filter reached.
                s = current("key Escape")
                assert (s["path"], s["filter"]) == (str(src / "nested"), "")
                s = current("key Alt+Left")
                assert s["path"] == str(src)
                # Without leaving the folder it restores the selection.
                run("select nested", "text bet")
                s = current("key Escape")
                assert (s["path"], s["cursor"]) == (str(src), "nested")
                # A missing folder is never committed.
                run("filter missing/")
                assert current("key Escape")["path"] == str(src)
                # The highlighted entry survives, and erasing goes back.
                s = current("filter ../ds", "wait", "key Escape")
                assert (s["path"], s["cursor"]) == (str(root), "dst")
                run(f"cd {src}", "text nested/")
                assert current("key Ctrl+A", "key Backspace")["path"] == str(src)
                run(f"cd {src}", undo)
                assert not (src / "nested").exists()
                run("new-file fresh")
                assert run(redo)["message"] == "Nothing to redo"

                # Partial paste records only the items Workbench created.
                (dst / "beta").write_text("keep")
                run("all", "copy", "focus 2", "paste", error=True)
                assert (dst / "fresh").exists()
                run("recover", undo)
                assert not (dst / "fresh").exists() and (dst / "beta").read_text() == "keep"
                run(again)
                assert (dst / "fresh").exists()
                run(undo)
                (dst / "beta").unlink()
                run("focus 1", "all", "cut", "focus 2", "paste")
                assert len(list(dst.iterdir())) == 2 and not list(src.iterdir())
                run("focus 1", undo)
                assert len(list(src.iterdir())) == 2 and not list(dst.iterdir())
                run("redo", "wait", "focus 2")
                trash = data / "Trash"
                (trash / "files" / "beta").write_text("older")
                (trash / "info" / "beta.trashinfo").write_text("older record")
                run("all", "trash")
                assert not list(dst.iterdir())
                run(undo)
                assert len(list(dst.iterdir())) == 2
                run(again, "wait", undo)
                assert len(list(dst.iterdir())) == 2
                assert (trash / "files" / "beta").read_text() == "older"
                assert (trash / "info" / "beta.trashinfo").read_text() == "older record"
                assert (dst / "beta").read_text() == ""
                run("all", "copy", "focus 1", "paste", "wait", undo)
                assert not list(src.iterdir()) and len(list(dst.iterdir())) == 2
                run(again)
                assert len(list(src.iterdir())) == 2
                run("select beta", "compress", "wait", undo)
                assert not (src / "beta.zip").exists()
                run(redo, "wait", "select beta.zip", "decompress", "wait", undo)
                assert not (src / "beta.zip.extracted").exists()
                run(again)
                assert (src / "beta.zip.extracted" / "beta").exists()

                # Conflicts can be fixed and retried. Never erase changed data.
                run("select beta", "rename gamma")
                (src / "beta").write_text("collision")
                run(undo, error=True)
                assert (src / "beta").read_text() == "collision" and (src / "gamma").exists()
                (src / "beta").unlink()
                run("recover", undo)
                assert (src / "beta").exists()
                run("new-file changed")
                (src / "changed").write_text("mine")
                run(undo, error=True)
                assert (src / "changed").read_text() == "mine"
                run("recover", "mkdir dir")
                (src / "dir" / "child").write_text("data")
                run(undo, error=True)
                assert (src / "dir" / "child").read_text() == "data"
                run("recover", "select dir", "copy", "focus 2", "paste")
                (dst / "dir" / "child").write_text("edit")
                run(undo, error=True)
                assert (dst / "dir" / "child").read_text() == "edit"
                run("recover", "select beta", "delete", "confirm")
                assert run(undo)["message"] == "Nothing to undo"

                # An active editor, including Save As, owns its shortcuts.
                run("new-file keep", "wait", "markdown", "text Hello")
                assert not current(undo)["modified"]
                assert current("palette Redo", "key Enter")["modified"]
                assert run("key Ctrl+S", "text note", undo)["edit"] == "Untitled.md"
                run(redo, "key Enter")
                assert (dst / "note.md").read_text() == "Hello"
                assert (dst / "keep").exists()
            finally:
                print("quit", file=proc.stdin, flush=True)
                proc.wait(timeout=10)
            assert proc.returncode == 0
    print("ok   undo and redo in file panes, search, fields and documents")


if __name__ == "__main__":
    main()
