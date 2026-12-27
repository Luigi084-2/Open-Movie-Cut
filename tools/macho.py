#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Helpers for macOS programs and libraries.

merge(arm, intel, out)  makes universal libraries from the ones of each processor
macho.py check <app>    fails unless the application is universal and complete
"""
import os, pathlib, shutil, struct, subprocess, sys

ARCHS = {0x0100000C: "arm64", 0x01000007: "x86_64"}

def tool(*names):
    for n in names:
        if shutil.which(n):
            return n
    sys.exit(f"{names[0]} not found")

def slices(path):
    """{"arm64": {...}, "x86_64": {...}} of a program or library, {} for any other file."""
    with open(path, "rb") as f:
        head = f.read(8)
        if len(head) < 8:
            return {}
        parts = []
        if head[:4] == b"\xca\xfe\xba\xbe":
            n = struct.unpack(">I", head[4:])[0]
            if n > 8: # a Java class
                return {}
            for i in range(n):
                kind, _, offset, _, _ = struct.unpack(">5I", f.read(20))
                parts.append((kind, offset))
        elif head[:4] == b"\xcf\xfa\xed\xfe":
            parts.append((struct.unpack("<I", head[4:])[0], 0))
        out = {}
        for kind, offset in parts:
            f.seek(offset)
            h = f.read(32)
            if h[:4] != b"\xcf\xfa\xed\xfe":
                return {}
            count, size = struct.unpack("<II", h[16:24])
            data, at = f.read(size), 0
            info = {"id": None, "needs": [], "rpaths": [], "min": None}
            for _ in range(count):
                cmd, length = struct.unpack("<II", data[at:at + 8])
                text = lambda: data[at + struct.unpack("<I", data[at + 8:at + 12])[0]:at + length].split(b"\0")[0].decode()
                if cmd == 0xD:
                    info["id"] = text()
                elif cmd in (0xC, 0x80000018, 0x8000001F): # needed, needed if there, passed on
                    info["needs"].append(text())
                elif cmd == 0x8000001C:
                    info["rpaths"].append(text())
                elif cmd in (0x32, 0x24):
                    v = struct.unpack("<I", data[at + (12 if cmd == 0x32 else 8):][:4])[0]
                    info["min"] = (v >> 16, v >> 8 & 255)
                at += length
            out[ARCHS.get(kind, hex(kind))] = info
        return out

def binaries(folder):
    for p in sorted(pathlib.Path(folder).rglob("*")):
        if p.is_file() and not p.is_symlink() and slices(p):
            yield p

def merge(arm, intel, out):
    """Copies arm to out, each library joined with its Intel twin and found through @rpath."""
    arm, intel, out = map(pathlib.Path, (arm, intel, out))
    shutil.copytree(arm, out, symlinks=True, dirs_exist_ok=True)
    lipo, rename = tool("lipo", "llvm-lipo", "llvm-lipo-18"), tool("install_name_tool", "llvm-install-name-tool", "llvm-install-name-tool-18")
    for p in list(binaries(out)):
        rest = p.relative_to(out)
        if not (intel / rest).is_file():
            sys.exit(f"{rest} has no Intel version")
        subprocess.run([lipo, "-create", str(arm / rest), str(intel / rest), "-output", str(p)], check=True)
        info = slices(p)
        if set(info) != {"arm64", "x86_64"}:
            sys.exit(f"{rest}: {', '.join(info)}")
        moved = lambda n: n and n.startswith("/") and not n.startswith(("/usr/lib/", "/System/"))
        args = []
        for s in info.values():
            if moved(s["id"]):
                args += ["-id", "@rpath/" + os.path.basename(s["id"])]
            for n in s["needs"]:
                if moved(n):
                    args += ["-change", n, "@rpath/" + os.path.basename(n)]
        for r in {r for s in info.values() for r in s["rpaths"] if r.startswith("/")}:
            args += ["-delete_rpath", r]
        if args:
            subprocess.run([rename, *args, str(p)], check=True)
        if shutil.which("codesign"): # the changes above broke the seal, without which nothing runs on Apple chips
            subprocess.run(["codesign", "--force", "--sign", "-", str(p)], check=True, stderr=subprocess.DEVNULL)

def check(app, newest={"arm64": (14, 0), "x86_64": (13, 0)}):
    app = pathlib.Path(app)
    main = app / "Contents/MacOS"
    bad, seen = [], 0
    for p in binaries(app):
        seen += 1
        name, info = p.relative_to(app), slices(p)
        if set(info) != {"arm64", "x86_64"}:
            bad.append(f"{name}: only {', '.join(info)}")
        for arch, s in info.items():
            if s["min"] and arch in newest and s["min"] > newest[arch]:
                bad.append(f"{name}: needs macOS {s['min'][0]}.{s['min'][1]} on {arch}")
            for r in s["rpaths"]:
                if r.startswith("/"):
                    bad.append(f"{name}: looks for libraries in {r}")
            for n in s["needs"]:
                if n.startswith(("/usr/lib/", "/System/")):
                    continue
                rest = n.split("/", 1)[1] if "/" in n else n
                roots = {"@executable_path": [main], "@loader_path": [p.parent],
                         "@rpath": [main / r.split("/", 1)[1] if r.startswith("@executable_path/") else p.parent / r.partition("/")[2]
                                    for r in s["rpaths"] + [r for x in main.iterdir() for r in slices(x).get(arch, {}).get("rpaths", [])] if r.startswith("@")]}.get(n.split("/")[0], [])
                if not any((r / rest).exists() for r in roots):
                    bad.append(f"{name}: {n} is not in the application ({arch})")
    if bad or seen < 20:
        sys.exit("\n".join(sorted(set(bad))) or f"only {seen} files")
    print(f"{seen} programs and libraries, all universal, nothing missing")

if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] != "check":
        sys.exit(__doc__)
    check(sys.argv[2])
