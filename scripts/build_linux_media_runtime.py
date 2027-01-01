#!/usr/bin/env python3
"""Build a private, pinned Linux FFmpeg runtime with CPU H264 support."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
SPECIFICATION = ROOT / "third_party/ffmpeg/linux-runtime.json"
MANIFEST = "linux-media-runtime.json"


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def contained_path(prefix: Path, relative: str) -> Path:
    path = prefix / relative
    if Path(relative).is_absolute() or not path.resolve().is_relative_to(prefix.resolve()):
        raise ValueError("Runtime manifest path escapes its prefix")
    return path


def verify_runtime(prefix: Path) -> dict:
    manifest = json.loads((prefix / MANIFEST).read_text(encoding="utf-8"))
    specification = json.loads(SPECIFICATION.read_text(encoding="utf-8"))
    if manifest["schema"] != 1 or manifest["configure"] != specification["configure"]:
        raise ValueError("Runtime manifest schema or configuration differs")
    if manifest["specification_sha256"] != sha256(SPECIFICATION):
        raise ValueError("Runtime specification differs from the pinned project specification")
    if manifest["sources"] != specification["sources"]:
        raise ValueError("Runtime source pins differ")
    expected_libraries = set(specification["library_abi"])
    if set(manifest["libraries"]) != expected_libraries:
        raise ValueError("Runtime library inventory differs")
    for name, entry in manifest["libraries"].items():
        if entry["abi"] != specification["library_abi"][name]:
            raise ValueError("Runtime library ABI differs")
        path = contained_path(prefix / "lib", entry["file"])
        if path.name != entry["file"] or not path.name.startswith("lib" + name + ".so."):
            raise ValueError("Runtime library filename differs")
        if not path.is_file() or sha256(path) != entry["sha256"]:
            raise ValueError("Runtime library checksum differs: " + name)
        if "lib" + name + ".so." + str(entry["abi"]) not in entry["aliases"]:
            raise ValueError("Runtime ABI alias is missing: " + name)
        for alias in entry["aliases"]:
            link = contained_path(prefix / "lib", alias)
            if not link.is_symlink() or os.readlink(link) != path.name:
                raise ValueError("Runtime library alias differs: " + alias)
    for relative, digest in manifest["notices"].items():
        if sha256(contained_path(prefix, relative)) != digest:
            raise ValueError("Runtime notice checksum differs")
    notice_root = "share/licenses/telegram-linux-media/"
    for name, relatives in specification["notices"].items():
        for relative in relatives:
            required = notice_root + name + "/" + relative
            if not any(path == required or path.startswith(required + "/")
                       for path in manifest["notices"]):
                raise ValueError("Runtime license notice is missing: " + required)
    return manifest


def fetch_source(cache: Path, name: str, specification: dict) -> Path:
    suffix = ".tar.xz" if specification["url"].endswith(".xz") else ".tar.gz"
    destination = cache / (name + "-" + specification["sha256"] + suffix)
    if destination.exists():
        if sha256(destination) != specification["sha256"]:
            raise ValueError("Cached source checksum differs: " + name)
        return destination
    started = time.monotonic()
    with tempfile.NamedTemporaryFile(prefix=name + "-", suffix=".part", dir=cache,
                                     delete=False) as output:
        partial = Path(output.name)
        with urllib.request.urlopen(specification["url"], timeout=45) as response:
            size = 0
            while block := response.read(128 * 1024):
                size += len(block)
                if size > 100_000_000 or time.monotonic() - started > 300:
                    raise RuntimeError("Pinned source download exceeded its budget")
                output.write(block)
    if sha256(partial) != specification["sha256"]:
        raise ValueError("Downloaded source checksum differs: " + name)
    partial.replace(destination)
    return destination


def extract_source(archive: Path, destination: Path) -> Path:
    destination.mkdir()
    with tarfile.open(archive) as source:
        source.extractall(destination, filter="data")
    children = list(destination.iterdir())
    if len(children) != 1 or not children[0].is_dir():
        raise ValueError("Source archive must contain exactly one directory")
    return children[0]


def run(command: list[str], cwd: Path, environment: dict[str, str]) -> None:
    print("Running:", " ".join(command), flush=True)
    subprocess.run(command, cwd=cwd, env=environment, check=True)


def build_runtime(prefix: Path, cache: Path, jobs: int) -> None:
    specification = json.loads(SPECIFICATION.read_text(encoding="utf-8"))
    if prefix.exists():
        verify_runtime(prefix)
        print("Verified existing private runtime:", prefix)
        return
    for tool in ("make", "cc", "c++", "nasm", "pkg-config", "patchelf"):
        if not shutil.which(tool):
            raise RuntimeError("Required build tool is unavailable: " + tool)
    cache.mkdir(parents=True, exist_ok=True)
    archives = {name: fetch_source(cache, name, pin)
                for name, pin in specification["sources"].items()}
    work = Path(tempfile.mkdtemp(prefix="linux-media-build-", dir=cache))
    sources = {name: extract_source(path, work / name) for name, path in archives.items()}
    upstream = json.loads((ROOT / "third_party/ffmpeg/UPSTREAM.json").read_text())
    for relative, digest in upstream["files"].items():
        if sha256(sources["ffmpeg"] / relative) != digest:
            raise ValueError("FFmpeg source differs from the vendored public headers: " + relative)
    prefix.mkdir(parents=True, exist_ok=False)
    environment = os.environ.copy()
    environment["PKG_CONFIG_PATH"] = str(prefix / "lib/pkgconfig") + os.pathsep + environment.get(
        "PKG_CONFIG_PATH", "")
    parallel = "-j" + str(jobs)
    run(["make", parallel, "BUILDTYPE=Release", "PREFIX=" + str(prefix), "install-shared"],
        sources["openh264"], environment)
    run(["make", "PREFIX=" + str(prefix), "install"], sources["nv_codec_headers"], environment)
    run([str(sources["ffmpeg"] / "configure"), "--prefix=" + str(prefix),
         *specification["configure"]], sources["ffmpeg"], environment)
    run(["make", parallel], sources["ffmpeg"], environment)
    run(["make", "install"], sources["ffmpeg"], environment)
    libraries = {}
    for name, abi in specification["library_abi"].items():
        candidates = [path for path in (prefix / "lib").glob("lib" + name + ".so.*")
                      if not path.is_symlink()]
        if len(candidates) != 1:
            raise ValueError("Expected one installed runtime library: " + name)
        path = candidates[0]
        run(["patchelf", "--set-rpath", "$ORIGIN", str(path)], work, environment)
        aliases = []
        for alias in sorted((prefix / "lib").glob("lib" + name + ".so*")):
            if alias.is_symlink():
                if alias.resolve() != path.resolve():
                    raise ValueError("Installed library alias escapes its library")
                alias.unlink()
                alias.symlink_to(path.name)
                aliases.append(alias.name)
        libraries[name] = {"file": path.name, "sha256": sha256(path),
                           "abi": abi, "aliases": aliases}
    notice_root = prefix / "share/licenses/telegram-linux-media"
    for name, relatives in specification["notices"].items():
        for relative in relatives:
            source = sources[name] / relative
            destination = notice_root / name / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            if source.is_dir():
                shutil.copytree(source, destination)
            else:
                shutil.copy2(source, destination)
    notices = {str(path.relative_to(prefix)): sha256(path)
               for path in sorted(notice_root.rglob("*")) if path.is_file()}
    manifest = {"schema": 1, "specification_sha256": sha256(SPECIFICATION),
                "sources": specification["sources"], "configure": specification["configure"],
                "libraries": libraries, "notices": notices}
    (prefix / MANIFEST).write_text(json.dumps(manifest, indent=4) + "\n", encoding="utf-8")
    verify_runtime(prefix)
    print("Built and verified private runtime:", prefix, flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path, required=True)
    parser.add_argument("--cache-dir", type=Path)
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("A native Linux host is required")
    if not 1 <= args.jobs <= 32:
        parser.error("--jobs must be between1 and32")
    prefix = args.prefix.absolute()
    if args.verify_only:
        verify_runtime(prefix)
    else:
        if args.cache_dir is None:
            parser.error("--cache-dir is required when building")
        build_runtime(prefix, args.cache_dir.absolute(), args.jobs)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
