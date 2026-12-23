#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Downloads ncnn, already compiled with Vulkan, for Windows or Linux.

usage: get-ncnn.py <folder>

The version is fixed and the file is checked, so every build uses the same bytes.
"""
import hashlib, io, os, pathlib, sys, urllib.request, zipfile

VERSION = "20261020"
FILES = {
    "win32": ("windows-vs2022-shared", "x64/", "7f39107af5ee4c1e657b8fd01e8b3cad6c0ab7fdbb0713532f01937134285b3d"),
    "linux": ("ubuntu-2204-shared", "", "d3152bf1bc0003b41f7cc8f50636df4fa28c87e63afaa21122e5f4bf759f50ca"),
}

def main():
    out = pathlib.Path(sys.argv[1])
    name, inside, digest = FILES["win32" if sys.platform == "win32" else "linux"]
    url = f"https://github.com/Tencent/ncnn/releases/download/{VERSION}/ncnn-{VERSION}-{name}.zip"
    data = urllib.request.urlopen(url, timeout=120).read()
    if hashlib.sha256(data).hexdigest() != digest:
        sys.exit(f"{url}: unexpected contents")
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
