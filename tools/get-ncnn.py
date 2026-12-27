#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Downloads ncnn, already compiled with Vulkan, for Windows, Linux or macOS.

usage: get-ncnn.py <folder> [win32|linux|darwin]

The version is fixed and the file is checked, so every build uses the same bytes.
"""
import hashlib, io, os, pathlib, sys, urllib.request, zipfile

VERSION = "20261020"
FILES = {
    "win32": ("windows-vs2022-shared", "x64/", "7f39107af5ee4c1e657b8fd01e8b3cad6c0ab7fdbb0713532f01937134285b3d"),
    "linux": ("ubuntu-2204-shared", "", "d3152bf1bc0003b41f7cc8f50636df4fa28c87e63afaa21122e5f4bf759f50ca"),
    "darwin": ("macos-vulkan", "", "fab47e1b97f5301ddb32ec7f7e0ba59ea5241adbed91a659a808598c0341534e"),
}

def main():
    out = pathlib.Path(sys.argv[1])
    system = sys.argv[2] if len(sys.argv) > 2 else sys.platform
    name, inside, digest = FILES[system]
    url = f"https://github.com/Tencent/ncnn/releases/download/{VERSION}/ncnn-{VERSION}-{name}.zip"
    data = urllib.request.urlopen(url, timeout=120).read()
    if hashlib.sha256(data).hexdigest() != digest:
        sys.exit(f"{url}: unexpected contents")
    if system == "darwin": # frameworks holding universal static libraries
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for i in z.infolist():
                parts = pathlib.PurePosixPath(i.filename).parts # x.framework/Versions/A/...
                if i.is_dir() or parts[1:3] != ("Versions", "A") or ".." in parts:
                    continue
                if parts[3:] == (parts[0].split(".")[0],):
                    target = out / "lib" / f"lib{parts[3]}.a"
                elif parts[0] == "ncnn.framework" and parts[3] == "Headers":
                    target = out.joinpath("include", *parts[4:])
                else:
                    continue
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(z.read(i))
        print("ncnn is in", out)
        return
    prefix = f"ncnn-{VERSION}-{name}/{inside}"
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for i in z.infolist():
            rest = i.filename[len(prefix):]
            if i.is_dir() or not i.filename.startswith(prefix) or ".." in pathlib.PurePosixPath(rest).parts:
                continue
            if not (rest.startswith(("include/", "lib/")) or rest.endswith(".dll")):
                continue
            target = out / rest
            target.parent.mkdir(parents=True, exist_ok=True)
            body = z.read(i)
            if (i.external_attr >> 16) & 0o170000 == 0o120000:  # symbolic link
                link = body.decode()
                if "/" in link:
                    sys.exit(f"{i.filename}: unexpected link")
                target.unlink(missing_ok=True)
                os.symlink(link, target)
            else:
                target.write_bytes(body)
    print("ncnn is in", out)

if __name__ == "__main__":
    main()
