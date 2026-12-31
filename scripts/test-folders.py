"""Reopen each pane in the folder it last showed, across real restarts."""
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
        one, two, three = (root / name for name in ("Downloads é", "repo", "three"))
        for folder in (one, two, three):
            folder.mkdir()
            (folder / "sub").mkdir()
        env = dict(os.environ, HOME=tmp, WORKBENCH_CONFIG=str(root / "config.json"),
                   SDL_AUDIO_DRIVER="dummy")
        env.setdefault("SDL_VIDEO_DRIVER", "dummy")

        def launch(*lines):
            script = "\n".join(["wait", *lines, "wait", "state", "quit"]) + "\n"
            out = subprocess.run([app, "--script", "-"], cwd=root, env=env, input=script, timeout=30,
                                 capture_output=True, encoding="utf-8", check=True).stdout
            state = json.loads(out.splitlines()[-1])
            assert not state["error"], state
            return [pane["path"] for pane in state["panes"]], state

        # A filter only visits a folder. Quitting right away still saves.
        launch(f"cd {one}", "focus 2", f"cd {two}", "text sub/")
        paths, state = launch()
        assert paths == [str(one), str(two)] and state["focus"] == 2, paths
        # Swapped and added panes keep their own folders.
        launch("swap", "focus 1", "split right", f"cd {three}")
        before, _ = launch()
        assert sorted(before) == sorted(map(str, (one, two, three))), before
        assert launch()[0] == before
        # Going back must not return to a folder from before the restart.
        two.rename(root / "gone")
        after, state = launch()
        assert after == [tmp if path == str(two) else path for path in before], after
        assert all(not pane["error"] for pane in state["panes"])
    print("ok   pane folders across restarts")


if __name__ == "__main__":
    main()
