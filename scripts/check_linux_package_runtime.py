"""Check a native Linux desktop runtime archive and its SDK-free installed app."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import posixpath
import re
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def file_digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def internal_link(name: str, target: str) -> None:
    if PurePosixPath(target).is_absolute():
        raise ValueError(f"Absolute package link: {name}")
    resolved = posixpath.normpath(posixpath.join(posixpath.dirname(name), target))
    if resolved == ".." or resolved.startswith("../"):
        raise ValueError(f"Package link leaves the payload: {name}")


def installed_entries(prefix: Path) -> dict[str, dict[str, object]]:
    entries = {}
    for path in sorted(prefix.rglob("*")):
        name = path.relative_to(prefix).as_posix()
        if path.is_symlink():
            target = os.readlink(path)
            internal_link(name, target)
            if not path.resolve(strict=True).is_relative_to(prefix):
                raise ValueError(f"Package link resolves outside the payload: {name}")
            entries[name] = {"kind": "link", "target": target}
        elif path.is_file():
            entries[name] = {"kind": "file", "sha256": file_digest(path),
                             "executable": bool(path.stat().st_mode & 0o111)}
        elif not path.is_dir():
            raise ValueError(f"Unsupported package entry: {name}")
    return entries


def archive_entries(archive: Path) -> dict[str, dict[str, object]]:
    entries = {}
    with tarfile.open(archive, "r:gz") as stream:
        members = stream.getmembers()
        tops = set()
        for member in members:
            path = PurePosixPath(member.name)
            if path.is_absolute() or ".." in path.parts or not path.parts:
                raise ValueError("Invalid package archive path")
            tops.add(path.parts[0])
        if len(tops) != 1:
            raise ValueError("Expected one package root in the archive")
        for member in members:
            path = PurePosixPath(member.name)
            if member.isdir():
                continue
            name = PurePosixPath(*path.parts[1:]).as_posix()
            if name == "." or name in entries:
                raise ValueError("Duplicate or invalid package archive entry")
            if member.issym():
                internal_link(name, member.linkname)
                entries[name] = {"kind": "link", "target": member.linkname}
            elif member.isfile():
                source = stream.extractfile(member)
                if source is None:
                    raise ValueError(f"Missing archive payload: {name}")
                with source:
                    digest = hashlib.file_digest(source, "sha256").hexdigest()
                entries[name] = {"kind": "file", "sha256": digest,
                                 "executable": bool(member.mode & 0o111)}
            else:
                raise ValueError(f"Unsupported package archive entry: {name}")
    return entries


def check_elf(binary: Path) -> None:
    with binary.open("rb") as stream:
        header = stream.read(20)
    machines = {"x86_64": 62, "aarch64": 183}
    machine = machines.get(platform.machine())
    if (machine is None or header[:6] != b"\x7fELF\x02\x01" or len(header) != 20
            or int.from_bytes(header[18:20], "little") != machine):
        raise ValueError("Expected a native 64-bit Linux desktop executable")


def verify(prefix: Path, archive: Path, evidence: Path) -> dict[str, object]:
    prefix = prefix.resolve(strict=True)
    archive = archive.resolve(strict=True)
    evidence = evidence.resolve()
    if evidence.is_relative_to(prefix):
        raise ValueError("Runtime evidence must be outside the package")
    binary = prefix / "bin/app_desktop"
    check_elf(binary)
    before = installed_entries(prefix)
    if not before or archive_entries(archive) != before:
        raise ValueError("Installed runtime and complete archive payload differ")
    required = ("bin/qt.conf", "share/applications/telegram-like.desktop",
                "share/icons/hicolor/256x256/apps/telegram-like.png")
    if any(name not in before for name in required):
        raise ValueError("Package is missing its runtime configuration or desktop resources")
    evidence.mkdir(parents=True, exist_ok=False)
    env = os.environ.copy()
    for name in ("QT_ROOT_DIR", "QTDIR", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH",
                 "QML_IMPORT_PATH", "QML2_IMPORT_PATH", "CMAKE_PREFIX_PATH", "LD_LIBRARY_PATH",
                 "LD_PRELOAD", "LD_DEBUG"):
        env.pop(name, None)
    result = subprocess.run(["ldd", str(binary)], env=env, capture_output=True,
                            text=True, check=True, timeout=30)
    (evidence / "ldd.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    resolved = re.findall(r"(libQt6\S+) => (\S+)", result.stdout)
    if ("not found" in result.stdout or not resolved
            or any(not Path(path).resolve(strict=True).is_relative_to(prefix)
                   for _, path in resolved)):
        raise ValueError("Packaged executable resolves missing or external Qt libraries")
    with tempfile.TemporaryDirectory(prefix="linux-package-runtime-") as temporary:
        scratch = Path(temporary)
        env.update(QT_QPA_PLATFORM="offscreen", LD_DEBUG="libs",
                   XDG_CONFIG_HOME=str(scratch / "config"), XDG_DATA_HOME=str(scratch / "data"),
                   XDG_CACHE_HOME=str(scratch / "cache"))
        command = [str(binary), "--gui-smoke", "--cache-file", "", "--smoke-theme", "light",
                   "--smoke-reference-map", str(ROOT / "docs/architecture/desktop-reference-map.json"),
                   "--smoke-save-dir", str(evidence / "frames")]
        with (evidence / "runtime.log").open("x", encoding="utf-8") as output:
            result = subprocess.run(command, cwd=scratch, env=env, stdout=output,
                                    stderr=subprocess.STDOUT, timeout=120)
    log = (evidence / "runtime.log").read_text(encoding="utf-8", errors="replace")
    if result.returncode or "[qt-version] compile=6.11.3 runtime=6.11.3" not in log:
        raise ValueError("Packaged native Qt 6.11.3 smoke failed; see runtime.log")
    loaded = [Path(value.strip()).resolve(strict=True)
              for value in re.findall(r"calling init:\s*([^\n]+)", log)
              if Path(value.strip()).name.startswith("libQt6")
              or Path(value.strip()).name == "libqoffscreen.so"]
    names = {path.name.split(".so", 1)[0] for path in loaded}
    if (not {"libQt6Core", "libQt6Gui", "libQt6Widgets", "libqoffscreen"}.issubset(names)
            or any(not path.is_relative_to(prefix) for path in loaded)):
        raise ValueError("Actual loaded Qt libraries or offscreen plugin are outside the package")
    if installed_entries(prefix) != before:
        raise ValueError("Packaged files changed during runtime verification")
    return {"passed": True, "validation_type": "real-product-path packaged native runtime",
            "preview_provider_used": True, "prefix": str(prefix), "files": before,
            "archive_sha256": file_digest(archive), "binary_sha256": file_digest(binary),
            "qt_version": "6.11.3", "host": platform.platform(), "libc": platform.libc_ver(),
            "loaded_modules": {str(path): file_digest(path) for path in loaded},
            "sdk_environment_removed_in_child": True, "archive_extracted": False,
            "physical_desktop_install_accepted": False, "whole_stages_accepted": False}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package-dir", type=Path, required=True)
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("Actual Linux package acceptance requires Linux")
    proof = verify(args.package_dir, args.archive, args.evidence_dir)
    (args.evidence_dir / "verification.json").write_text(
        json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] Linux runtime archive and SDK-free packaged Qt/plugin origins")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
