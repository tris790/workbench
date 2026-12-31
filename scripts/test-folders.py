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

        # New and parked panes follow the focused pane, or the start folder when set.
        assert launch(f"cd {one}", "layout 1", "layout 4")[0] == [str(one)] * 4
        assert launch("layout 1", f"cd {two}", "layout 2")[0] == [str(two)] * 2
        config = root / "config.json"
        original = config.read_text(encoding="utf-8")
        settings = json.loads(original)
        for start, path in (("three", three), ("~/repo", two), ("missing", root)):
            config.write_text(json.dumps({**settings, "start": start}), encoding="utf-8")
            for lines in (("layout 2",), ("layout 3",), ("split right",)):
                assert launch("layout 1", f"cd {one}", *lines)[0] == [str(one)] + [str(path)] * (
                    2 if lines == ("layout 3",) else 1), (start, lines)
        # The start folder also applies on the first launch, before a layout is saved.
        config.write_text(json.dumps({**settings, "start": "three"}), encoding="utf-8")
        Path(f"{config}.layout.json").unlink()
        assert launch()[0][1:] == [str(three)]
        config.write_text(original, encoding="utf-8")
        launch("layout 2")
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
        # Quick clicks on neighboring rows only select, even when the system counts a double-click.
        for name in ("a", "b"):
            (three / name).mkdir()
        reset = ("layout 1", f"cd {three}", "wait")
        box = launch(*reset)[1]["panes"][0]["bounds"]
        x, y = box[0] + 100, box[1] + 28 + 25 + 14
        for clicks, path in (([(0, 1), (0, 2)], "a"), ([(0, 1), (1, 2)], ""),
                             ([(0, 1), (1, 2), (0, 3)], ""), ([(0, 1), (1, 2), (1, 3)], "b"),
                             ([(0, 1), (0, 1)], "")):
            lines = [f"click {x} {y + 28 * row} {count}" for row, count in clicks]
            assert launch(*reset, *lines)[0] == [str(three / path)], clicks
    print("ok   pane folders across restarts")


if __name__ == "__main__":
    main()
