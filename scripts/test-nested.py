"""Search below a folder with Ctrl+F and act on the results."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        tree, other = root / "tree", root / "other"
        other.mkdir()
        accent = "cafe\u0301"  # decomposed on disk, matched and shown composed
        for name in ("alpha/beta/needle.txt", "alpha/needle/inner needle.md", f"alpha/{accent}/notes.txt",
                     "needless/x.txt", "node_modules/pkg/needle.js", ".secret/needle.txt", "top needle.txt",
                     "src/app/main.c", "src/other/main.c"):
            path = tree / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(name, encoding="utf-8")
        if os.name == "nt":  # Junctions need no extra rights.
            subprocess.run(["cmd", "/c", "mklink", "/J", str(tree / "loop"), str(tree)], check=True, capture_output=True)
        else:
            (tree / "loop").symlink_to(tree, target_is_directory=True)
        for i in range(3000):
            (tree / "many" / str(i % 30)).mkdir(parents=True, exist_ok=True)
            (tree / "many" / str(i % 30) / f"item{i}.dat").touch()
        env = dict(os.environ, HOME=tmp, USERPROFILE=tmp, WORKBENCH_CONFIG=str(root / "config.json"), SDL_AUDIO_DRIVER="dummy")
        env.setdefault("SDL_VIDEO_DRIVER", "dummy")

        def run(*lines, error=""):
            script = "\n".join(["wait", "layout 2", "focus 2", f"cd {other.as_posix()}", "focus 1", f"cd {tree.as_posix()}", "wait",
                                *lines, "wait", "quit"]) + "\n"
            done = subprocess.run([app, "--script", "-"], cwd=root, env=env, input=script, timeout=30,
                                  capture_output=True, encoding="utf-8")
            replies = [json.loads(line) for line in done.stdout.splitlines()]
            states = [reply for reply in replies if isinstance(reply, dict)]
            assert all(error in s["error"] if error else not s["error"] for s in states[-1:]), states
            return replies

        def names(rows):
            return [row["name"] for row in rows]

        # The bar opens on the untouched listing and matches names at any depth.
        opened, rows, state = run("key Ctrl+F", "state", "text needle", "wait", "list", "state")
        pane = opened["panes"][0]
        assert pane["nested"] and pane["filter"] == "" and pane["rows"] == 7, pane
        found = names(rows)
        assert set(found) == {"alpha/beta/needle.txt", "alpha/needle", "alpha/needle/inner needle.md",
                              "needless", "needless/x.txt", "top needle.txt"}, found
        assert found[0] == "needless" and state["panes"][0]["cursor"] == found[0], found
        assert next(row for row in rows if row["name"] == "alpha/needle")["folder"]

        # Terms combine, folders narrow the match, links and skipped folders are not entered.
        rows = run("nested src main", "wait", "list", "nested app/main", "wait", "list", "nested zzz", "wait", "list",
                   "nested café notes", "wait", "list", "nested loop", "wait", "list", "nested node", "wait", "list",
                   "nested item1234", "wait", "list", "nested item", "wait", "state")
        assert set(names(rows[0])) == {"src/app/main.c", "src/other/main.c"}
        assert names(rows[1]) == ["src/app/main.c"] and rows[2] == []
        assert names(rows[3]) == [f"alpha/{accent}/notes.txt"]
        assert names(rows[4]) == ["loop"] and names(rows[5]) == ["node_modules"]
        assert names(rows[6]) == ["many/4/item1234.dat"] and rows[7]["panes"][0]["rows"] == 3000

        # Typing, deleting and retyping always agree with a fresh search.
        rows = run("key Ctrl+F", "text need", "text le", "key Backspace", "text l", "key Ctrl+A", "text x", "key Backspace",
                   "text needle", "key Ctrl+Z", "key Ctrl+Shift+Z", "wait", "list")[0]
        assert names(rows) == found

        # Escape restores the folder. Toggling keeps the query. Backspace on an empty bar stays here.
        states = run("select src", "key Ctrl+F", "text main", "wait", "key Escape", "wait", "state",
                     "key Ctrl+F", "text needle", "wait", "key Ctrl+F", "wait", "state",
                     "key Escape", "key Ctrl+F", "key Backspace", "wait", "state", "key Backspace", "wait", "state")
        assert [(s["panes"][0]["nested"], s["panes"][0]["filter"], s["panes"][0]["cursor"]) for s in states[:3]] == [
            (False, "", "src"), (False, "needle", "needless"), (False, "", "src")], states
        assert states[2]["panes"][0]["path"] == tree.as_posix() and states[3]["panes"][0]["path"] == root.as_posix()

        # Enter pressed before any result waits for it, then shows the file in its folder.
        states = run("key Ctrl+F", "text inner", "key Enter", "wait", "state", "key Alt+Left", "wait",
                     "nested beta", "wait", "key Enter", "wait", "state",
                     "filter ../../src/ma", "key Ctrl+F", "wait", "state")
        assert states[0]["panes"][0]["path"] == (tree / "alpha/needle").as_posix()
        assert states[0]["panes"][0]["cursor"] == "inner needle.md" and not states[0]["panes"][0]["nested"]
        assert states[1]["panes"][0]["path"] == (tree / "alpha/beta").as_posix()
        pane = states[2]["panes"][0]
        assert pane["path"] == (tree / "src").as_posix() and pane["nested"] and pane["filter"] == "ma", pane

        # A rename stays in the entry's own folder.
        state = run("nested beta/needle", "wait", "key F2", "key Ctrl+A", "text renamed.txt", "key Enter", "wait",
                    "state", "refresh", "nested renamed", "wait", "state")[-1]
        assert (tree / "alpha/beta/renamed.txt").exists() and not (tree / "renamed.txt").exists()
        assert state["panes"][0]["cursor"] == "alpha/beta/renamed.txt", state

        # A folder and its contents both match. The copy takes the folder once.
        run("nested alpha/needle", "wait", "all", "copy", "focus 2", "paste", "wait", "state")
        assert (other / "needle/inner needle.md").exists() and not (other / "inner needle.md").exists()
        run("nested alpha/needle", "wait", "all", "delete", "confirm", "wait", "state")
        assert not (tree / "alpha/needle").exists() and (tree / "alpha/beta").exists()
    print("ok   nested search")


if __name__ == "__main__":
    main()
