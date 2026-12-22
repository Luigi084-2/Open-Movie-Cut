#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Downloads OpenCASCADE, already compiled, for Windows or Linux.

usage: get-occt.py <folder>

The libraries come from the packages the Netgen project publishes on PyPI. The
version is fixed and each file is checked, so every build uses the same bytes.
"""
import hashlib, io, pathlib, shutil, sys, urllib.request, zipfile

HOST = "https://files.pythonhosted.org/packages/"
FILES = {
    "win32": ["9b/61/4a7f5860779182e807628c0350d5ffaf7d6a888437dde6f6b04c29ca92f7/netgen_occt-8.0.1.2-py3-none-win_amd64.whl#a238b9c841d3c09ce5282381ebe7ec8105d90569edff3fa554586c47e4e191ac", "14/f0/2c8cfafa44cd47f227d0017570135072fafcf930d3a9aae324db99953a91/netgen_occt_devel-8.0.1.2-py3-none-win_amd64.whl#f261f357ff5ae1f3f6196198ee4caef71beaa9e65be0e097d0b7a7200b470d2d"],
    "linux": ["33/18/7c08c56a4abd3cc8a3927c0ac9e01083b914e769e0e329b04a2d8ad38b44/netgen_occt-8.0.1.2-py3-none-manylinux_2_17_x86_64.manylinux2014_x86_64.whl#3536d27117006589fcf79a3f56c816a714a3141a0abe152e603f161bc7583a47", "a2/2e/4d7e0c77f9a9b6e52ab8657b3b7ff71284a58be4660c55824abc95c6e75d/netgen_occt_devel-8.0.1.2-py3-none-manylinux_2_17_x86_64.manylinux2014_x86_64.whl#e8cb06d66930de120c067083e9ff6f973bb5d862e04ab4b91d95cb068c3a6a9f"],
}

def main():
    out = pathlib.Path(sys.argv[1])
    for entry in FILES["win32" if sys.platform == "win32" else "linux"]:
        path, digest = entry.split("#")
        data = urllib.request.urlopen(HOST + path, timeout=120).read()
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit(f"{path}: unexpected contents")
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for i in z.infolist():
                parts = pathlib.PurePosixPath(i.filename).parts
                if i.is_dir() or len(parts) < 4 or parts[1] != "data" or ".." in parts:
                    if not i.is_dir() and "license" in i.filename.lower():
                        (out / "licenses").mkdir(parents=True, exist_ok=True)
                        (out / "licenses" / parts[-1]).write_bytes(z.read(i))
                    continue
                target = out.joinpath(*parts[2:])
                target.parent.mkdir(parents=True, exist_ok=True)
                with z.open(i) as src, open(target, "wb") as dst:
                    shutil.copyfileobj(src, dst)
    print("OpenCASCADE is in", out)

if __name__ == "__main__":
    main()
