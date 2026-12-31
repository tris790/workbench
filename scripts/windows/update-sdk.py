#!/usr/bin/env python3
"""Refresh sdk.lock, the pinned MSYS2 UCRT64 packages used by build-windows.sh."""
import io
import pathlib
import re
import subprocess
import tarfile
import urllib.request

URL = "https://repo.msys2.org/mingw/ucrt64/ucrt64.db"
PREFIX = "mingw-w64-ucrt-x86_64-"
# Headers, import libraries and DLLs only. Clang and Blood run natively.
ROOTS = "crt headers winpthreads compiler-rt sdl3 sdl3-ttf ffmpeg poppler pango libarchive librsvg".split()


def bare(name):
    return re.split("[<>=]", name)[0]


def main():
    with urllib.request.urlopen(URL) as response:
        data = subprocess.run(["zstd", "-dc"], input=response.read(), stdout=subprocess.PIPE, check=True).stdout
    packages, provides = {}, {}
    with tarfile.open(fileobj=io.BytesIO(data)) as db:
        for member in db:
            if not member.name.endswith("/desc"):
                continue
            fields, key = {}, None
            for line in db.extractfile(member).read().decode().splitlines():
                if re.fullmatch("%[A-Z0-9]+%", line):
                    key = line.strip("%")
                    fields[key] = []
                elif line:
                    fields[key].append(line)
            name = fields["NAME"][0]
            packages[name] = fields
            for item in fields.get("PROVIDES", []):
                provides.setdefault(bare(item), name)
    wanted, queue = set(), [PREFIX + name for name in ROOTS]
    while queue:
        name = bare(queue.pop())
        name = name if name in packages else provides[name]
        if name not in wanted:
            wanted.add(name)
            queue += packages[name].get("DEPENDS", [])
    lines = [f"{packages[n]['SHA256SUM'][0]}  {packages[n]['FILENAME'][0]}\n" for n in sorted(wanted)]
    pathlib.Path(__file__).with_name("sdk.lock").write_text("".join(lines), newline="\n")
    size = sum(int(packages[n]["CSIZE"][0]) for n in wanted) / 1e6
    print(f"Pinned {len(wanted)} packages, {size:.0f} MB to download")


main()
