# SPDX-License-Identifier: GPL-2.0-or-later
"""Package independently built modules. Run only on your own trusted build output.

python tools/package_mods.py BUILD_DIR STAGING_DIR [--only ID]
Copy the .mod files and the separate trust list to the corresponding game folders.
Never generate a trust list for downloaded archives or binaries of unknown provenance.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def publish(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        temp = Path(out.name)
        try:
            out.write(data)
            out.close()
            temp.replace(path)
        finally:
            temp.unlink(missing_ok=True)


def build(source, binaries, staging):
    manifest = json.loads(source.read_text(encoding="utf8"))
    mod_id = manifest["id"]
    if source.parent.name != mod_id or manifest["module"] != "v1":
        raise ValueError(f"Invalid module manifest {source}")
    extension = ".dll" if os.name == "nt" else ".so"
    library = binaries / (mod_id + extension)
    if not library.is_file() and extension == ".so":
        library = binaries / ("lib" + mod_id + extension)
    assets = source.parent / "textures"
    folder = manifest.get("textures")
    files = {"mod.json": source.read_bytes(), "module" + extension: library.read_bytes()}
    if folder:
        if Path(folder).name != folder or folder in (".", ".."):
            raise ValueError("Expected texture directory name")
        textures = sorted(assets.glob("*.png"))
        if not textures:
            raise ValueError(f"Empty texture directory {folder}")
        for texture in textures:
            files[f"textures/{folder}/{texture.name}"] = texture.read_bytes()
    with tempfile.SpooledTemporaryFile() as stream:
        with zipfile.ZipFile(stream, "w", allowZip64=False) as package:
            for name, data in files.items():
                entry = zipfile.ZipInfo(name)
                entry.create_system = 0
                package.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)
        stream.seek(0)
        data = stream.read()
    digest = hashlib.sha256(data).hexdigest()
    publish(staging / "mods" / (mod_id + ".mod"), data)
    print(f"{mod_id}.mod {digest}")
    return digest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binaries", type=Path)
    parser.add_argument("staging", type=Path)
    parser.add_argument("--only", help="Build just one module by ID")
    args = parser.parse_args()
    staging = args.staging.resolve()
    if (staging / "eboot.bin").exists() or (staging / "game.zar").exists():
        parser.error("Choose a separate staging directory, not a game installation.")
    sources = sorted(ROOT.glob("*/mod.json"))
    if args.only:
        sources = [source for source in sources if source.parent.name == args.only]
    if not sources:
        parser.error("No module manifests found")
    hashes = [build(src, args.binaries, staging) for src in sources]
    path = staging / "_rehooked_/trusted-modules.txt"
    if args.only and path.is_file():
        hashes.extend(path.read_text(encoding="ascii").splitlines())
    publish(path, ("\n".join(sorted(set(hashes))) + "\n").encode("ascii"))


if __name__ == "__main__":
    main()
