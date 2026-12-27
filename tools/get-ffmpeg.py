#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Downloads FFmpeg, already compiled, for Windows, Linux or macOS.

usage: get-ffmpeg.py <folder> [win32|linux|darwin]

The version is fixed and the file is checked, so every build uses the same bytes.
The project keeps the last build of each month for two years: to update, take one
of those and copy its name and its two sums from checksums.sha256.
It has nothing for macOS: that one comes from the PyAV project, which has a
build for each processor, joined here.
"""
import hashlib, pathlib, shutil, sys, tarfile, tempfile, time, urllib.request, zipfile

BUILD = "autobuild-2026-11-30-12-45"
NAME = "ffmpeg-n8.1.3-1018-g945159fc5b"
FILES = {
    "win32": ("win64-gpl-shared-8.1.zip", "c857d67074b27ebbe31f22aaffea840dbf471d199c141b7fa89f1f18c28c4022"),
    "linux": ("linux64-gpl-shared-8.1.tar.xz", "e74164b65c9ea1487ace76af2c1ff7b3b1476bd4d62bd584b0fd986e0a8f3222"),
}
MAC = "https://github.com/PyAV-Org/pyav-ffmpeg/releases/download/8.1.3-1/ffmpeg-macos-"
MAC_FILES = {
    "arm64": "ae66617bdfd4edbb50e0f90e1bc15dfe1acb60b7e95248479d7fe06a66cb9327",
    "x86_64": "8e9dc26081d0c1dd2627d0a6d38867562d27b6c3c6e819ad642f522c2c11f5c4",
}

def mac(out):
    import macho
    with tempfile.TemporaryDirectory(dir=out.absolute().parent) as tmp:
        tmp = pathlib.Path(tmp)
        for arch, digest in MAC_FILES.items():
            download(f"{MAC}{arch}.tar.gz", tmp / "file")
            if hashlib.sha256((tmp / "file").read_bytes()).hexdigest() != digest:
                sys.exit(f"{MAC}{arch}.tar.gz: unexpected contents")
            with tarfile.open(tmp / "file") as t:
                t.extractall(tmp / arch, filter="data")
        macho.merge(tmp / "arm64", tmp / "x86_64", out)
    print("FFmpeg is in", out)

def download(url, to):
    for left in (2, 1, 0):
        try:
            with urllib.request.urlopen(url, timeout=120) as r, open(to, "wb") as f:
                shutil.copyfileobj(r, f)
            return
        except OSError as e:
            if not left:
                sys.exit(f"{url}: {e}")
            time.sleep(10)

def main():
    out = pathlib.Path(sys.argv[1])
    system = sys.argv[2] if len(sys.argv) > 2 else sys.platform
    if out.exists():
        sys.exit(f"{out} is there already")
    if system == "darwin":
        return mac(out)
    end, digest = FILES[system]
    url = f"https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/{BUILD}/{NAME}-{end}"
    with tempfile.TemporaryDirectory(dir=out.absolute().parent) as tmp:
        file = pathlib.Path(tmp) / "file"
        download(url, file)
        if hashlib.sha256(file.read_bytes()).hexdigest() != digest:
            sys.exit(f"{url}: unexpected contents")
        if end.endswith(".zip"):
            with zipfile.ZipFile(file) as z:
                z.extractall(pathlib.Path(tmp) / "x")
        else:
            with tarfile.open(file) as t:
                t.extractall(pathlib.Path(tmp) / "x", filter="data")
        (inside,) = (pathlib.Path(tmp) / "x").iterdir()
        inside.rename(out)
    print("FFmpeg is in", out)

if __name__ == "__main__":
    main()
