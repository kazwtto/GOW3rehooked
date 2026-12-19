# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the loader test against synthetic archives. Run with Python 3 and a C++23 compiler."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def archive(path, asset, mod_id=None, mixed=False):
    with zipfile.ZipFile(path, "w") as package:
        if mod_id:
            manifest = dict(schema=1, id=mod_id, name="Test")
            if mixed:
                manifest["module"] = "v1"
                package.writestr("module.dll" if os.name == "nt" else "module.so", b"not a library")
            package.writestr("mod.json", json.dumps(manifest))
        package.writestr(asset, b"sample" * 64, zipfile.ZIP_DEFLATED)


def run(base):
    compiler = os.environ.get("CXX", "g++")
    (base / ".synthetic-loader-fixture").touch(exist_ok=False)
    fixture = base / "fixture"
    mods = fixture / "mods"
    mods.mkdir(parents=True)
    (fixture / "_rehooked_/settings").mkdir(parents=True)
    hashes = []
    for index, result in enumerate((123, 456, 789), 1):
        letter = "ABC"[index - 1]
        mod_id = "sample-" + letter.lower()
        source = base / "sample.cpp"
        source.write_text(f'extern "C" int ModExample() {{ return {result}; }}\n')
        target = base / (mod_id + (".dll" if os.name == "nt" else ".so"))
        subprocess.run([compiler, "-shared", "-fPIC", source, "-o", target], check=True)
        manifest = dict(schema=1, id=mod_id, module="v1", name="Sample " + letter,
                        original="EXEC/WAD/PS4_LE/BASE.WAD")
        if index == 1:
            manifest.update(name_pt="Exemplo A", previous="abcdef0123456789",
                            option1="first_option", option1_en="First",
                            option2="second_option", option2_en="Second")
        path = mods / f"{index}.mod"
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as package:
            package.write(target, "module" + target.suffix)
            package.writestr("mod.json", json.dumps(manifest))
            package.writestr(f"textures/{mod_id}/pixel.png", b"sample")
        hashes.append(hashlib.sha256(path.read_bytes()).hexdigest())
    (fixture / "_rehooked_/trusted-modules.txt").write_text("\n".join(hashes) + "\n")
    # Modifying even a display field invalidates the trust decision.
    with zipfile.ZipFile(mods / "3.mod") as original, zipfile.ZipFile(mods / "7.mod", "w") as modified:
        for name in original.namelist():
            data = original.read(name)
            if name == "mod.json":
                data = data.replace(b"Sample C", b"Edited C")
            modified.writestr(name, data)
    (mods / "3.mod").unlink()
    archive(mods / "0.zip", "EXEC/image.png", "sample-a", mixed=True)
    archive(mods / "3.zip", "files/EXEC/WAD/PS4_LE/base.wad")
    corrupt = mods / "4.zip"
    archive(corrupt, asset="EXEC/bad.png")
    data = bytearray(corrupt.read_bytes())
    data[data.index(b"PK\x01\x02") + 16] ^= 1
    corrupt.write_bytes(data)
    archive(mods / "5.zip", "EXEC/valid.png", "sample-a")
    archive(mods / "6.zip", "EXEC/image.png", "sample-b", mixed=True)
    expected = hashlib.sha256((mods / "1.mod").read_bytes()).hexdigest()
    (base / "expected.txt").write_text(expected)
    # Simulate an interrupted or externally modified cache before first load.
    cache = fixture / "_rehooked_/mod_cache" / expected
    with zipfile.ZipFile(mods / "1.mod") as package:
        for name in package.namelist():
            if name == "mod.json":
                continue
            path = cache / name
            path.parent.mkdir(parents=True, exist_ok=True)
            data = package.read(name)
            path.write_bytes(bytes(len(data)) if name.startswith("module.") else data)

    src = ROOT / "src"
    target = base / ("test-loader.exe" if os.name == "nt" else "test-loader")
    flags = [] if os.name == "nt" else ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run([
        os.environ.get("CXX", "g++"), "-std=c++23", *flags, "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN",
        "-iquote", src, "-I", src / "externals/stb", "-I", src / "externals/xxhash",
        src / "main/mods.cpp", ROOT / "tools/test_mods.cpp", "-lavutil", "-o", target,
    ], cwd=base, check=True)
    subprocess.run([target], cwd=base, check=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        run(Path(temp).resolve())
