#!/usr/bin/env python3
"""Exercise preview timeline input and rendering with disposable silent media."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave

from PIL import Image


app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    with wave.open(str(root / "track.wav"), "wb") as wav:
        wav.setparams((1, 2, 8000, 0, "NONE", ""))
        wav.writeframes(bytes(16 * 8000 * 2))
    # The final picture spans 3.5–4.0 s and the sound runs slightly longer.
    if shutil.which("ffmpeg"):
        subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=64x48:r=2:d=4",
                        "-f", "lavfi", "-i", "anullsrc=d=4.1", "-c:v", "mpeg4", "slow.mp4"],
                       cwd=root, check=True, timeout=10)

    env = dict(os.environ, WORKBENCH_CONFIG=str(root / "config.json"),
               SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy")
    with subprocess.Popen([app, "--script", "-"], cwd=root, env=env, text=True,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        def run(*commands, expected="audio"):
            print(*commands, "wait", "state", sep="\n", file=proc.stdin, flush=True)
            state = json.loads(proc.stdout.readline())
            assert not state["error"] and state["preview"] == expected, state
            return state

        def capture(name, *commands):
            run(*commands, "wait", f"capture {name}.png")
            with Image.open(root / f"{name}.png") as frame:
                return frame.crop((left, y - 50, left + width, y + 40))

        try:
            state = run("wait", "select track.wav", "preview on", "preview-width 349")
            left, top, width, height = state["previewBounds"]
            y = top + height - 45
            start, end = left + 15, left + width - 14
            quarter, mid = start + (end - start) // 4, (start + end) // 2

            idle = capture("idle", "motion 0 0")
            hover = capture("hover", f"motion {quarter} {y-8}")
            moved = capture("moved", f"motion {mid} {y+8}")
            assert hover.getpixel((quarter-left, 50)) == moved.getpixel((mid-left, 50))
            assert hover.getpixel((quarter-left, 50)) != moved.getpixel((quarter-left, 50))
            assert hover.crop((0, 0, width, 40)) != moved.crop((0, 0, width, 40))
            assert capture("leave", "motion 0 0") == idle

            # The committed position must match a normal seek to the same time.
            halfway = capture("halfway", f"click {mid} {y}", "motion 0 0")
            assert halfway != idle
            assert capture("relative", "seek -8", "wait", "seek 8") == halfway
            drag = [f"down {mid} {y}", f"motion {quarter} {y-70}"]
            assert capture("drag", *drag).getpixel((quarter-left, 50)) != halfway.getpixel((quarter-left, 50))
            assert capture("cancel", "key Escape", f"up {quarter} {y-70}") == halfway
            dropped = capture("drop", *drag, f"up {quarter} {y-70}")
            assert dropped != halfway and capture("resume", "seek 4") == halfway
            assert capture("start", f"down {mid} {y}", "up 0 0") == idle
            run(f"click {start} {y+22}", "wait", f"click {mid} {y}", expected="playing")
            if (root / "slow.mp4").exists():
                run("select slow.mp4", "wait", f"click {end} {y}", expected="video")
        finally:
            print("quit", file=proc.stdin, flush=True)
            proc.wait(timeout=5)
print("ok   timeline hover, click, drag, cancellation and playback state")
