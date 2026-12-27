#!/usr/bin/env python3
"""Writes update.json (version + SHA-256 of each package) for the self-updater."""
import hashlib, json, pathlib, sys

folder, version = pathlib.Path(sys.argv[1]), sys.argv[2]
files = {}
for key, suffix in (("windows", "-setup.exe"), ("deb", ".deb"), ("rpm", ".rpm"), ("mac", ".dmg")):
    for f in folder.iterdir():
        if f.name.endswith(suffix):
            files[key] = {"name": f.name, "size": f.stat().st_size, "sha256": hashlib.sha256(f.read_bytes()).hexdigest()}
(folder / "update.json").write_text(json.dumps({"version": version, "files": files}, indent=1))
print(json.dumps(files, indent=1))
