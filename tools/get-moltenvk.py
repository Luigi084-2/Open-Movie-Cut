#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Downloads MoltenVK, which runs Vulkan programs on the graphics cards of the Macs.

usage: get-moltenvk.py <folder>

The version is fixed and the file is checked, so every build uses the same bytes.
"""
import hashlib, io, pathlib, sys, tarfile, urllib.request

URL = "https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar"
SUM = "f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e"

def main():
    out = pathlib.Path(sys.argv[1])
    data = urllib.request.urlopen(URL, timeout=120).read()
    if hashlib.sha256(data).hexdigest() != SUM:
        sys.exit(f"{URL}: unexpected contents")
    with tarfile.open(fileobj=io.BytesIO(data)) as t:
        for i in t:
            name = i.name
            if not i.isfile() or ".." in pathlib.PurePosixPath(name).parts:
                continue
            if name == "MoltenVK/LICENSE":
                to = "LICENSE"
            elif name.endswith("dylib/macOS/libMoltenVK.dylib"):
                to = "lib/libMoltenVK.dylib"
            elif name.startswith("MoltenVK/MoltenVK/include/"):
                to = name[len("MoltenVK/MoltenVK/"):]
            else:
                continue
            (out / to).parent.mkdir(parents=True, exist_ok=True)
            (out / to).write_bytes(t.extractfile(i).read())
    if not (out / "lib/libMoltenVK.dylib").exists():
        sys.exit("libMoltenVK.dylib not found in the archive")
    print("MoltenVK is in", out)

if __name__ == "__main__":
    main()
