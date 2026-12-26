#!/usr/bin/env python3
"""Capture a 24 kHz mono WAV preview through SDL without using the speakers."""
from array import array
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import wave


app = Path(sys.argv[1] if len(sys.argv) > 1 else "build/workbench").resolve()
frames = 12000


def tone(t):
    return math.cos(2 * math.pi * 997 * t)


with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    files = root / "files"
    files.mkdir()
    with wave.open(str(files / "mono.wav"), "wb") as wav:
        wav.setparams((1, 2, 24000, frames, "NONE", ""))
        wav.writeframes(array("h", (round(16384 * tone(i / 24000)) for i in range(frames))))

    capture = root / "preview.raw"
    env = dict(os.environ, WORKBENCH_CONFIG=str(root / "config.json"),
               SDL_VIDEO_DRIVER=os.getenv("SDL_VIDEO_DRIVER", "dummy"),
               SDL_AUDIO_DRIVER="disk", SDL_AUDIO_DISK_OUTPUT_FILE=str(capture),
               SDL_AUDIO_FORMAT="F32", SDL_AUDIO_FREQUENCY="48000", SDL_AUDIO_CHANNELS="2")
    result = subprocess.run([app, "--script", "-"], cwd=root, env=env, timeout=15,
                            input=f"""cd {files}
wait
select mono.wav
preview on
wait
play
wait 1000
state
quit
""", text=True, stdout=subprocess.PIPE, check=True)
    state = json.loads(result.stdout)
    assert not state["error"] and state["preview"] == "audio", state
    output = array("f", capture.read_bytes())

# Ignore silent padding from the device. Both ends of the tone are nonzero.
left = output[::2]
assert left == output[1::2]
start = next(i for i, sample in enumerate(left) if sample)
end = len(left) - next(i for i, sample in enumerate(reversed(left)) if sample)
assert end - start == 2 * frames, f"expected {2 * frames} frames, got {end - start}"
# Exclude the filter edges at the very start and end, but check every packet boundary.
peak = left[start]
error = max(abs(left[start + i] / peak - tone(i / 48000)) for i in range(32, 2 * frames - 32))
assert error < 0.001, f"discontinuous playback (max error {error})"
print("ok   continuous 24 kHz mono WAV playback")
