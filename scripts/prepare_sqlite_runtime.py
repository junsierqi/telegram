"""Prepare an owned Windows CPython venv with a verified SQLite dependency."""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import importlib.util
import json
import os
import platform
import shutil
import stat
import subprocess
import sys
import urllib.request
import venv
import zipfile
from pathlib import Path

SQLITE_URL = "https://www.sqlite.org/2026/sqlite-dll-win-x64-3510300.zip"
ARCHIVE_SHA256 = "ea004f52ba873cc54d1cb908c2f7cf48c3064061d9ee3ded6a309284da5ff411"
DLL_SHA256 = "0f5f59edc42c2138249d0386b6417125e4e4dd31706c4f4636441de45cb7dfa1"
SOURCE_ID = "2026-03-13 10:38:09 737ae4a34738ffa0c3ff7f9bb18df914dd1cad163f28fd6b6e114a344fe6d618"
MARKER = "telegram-like-sqlite-runtime.json"
PAYLOAD = Path("Lib/site-packages/telegram_like_sqlite_runtime")
PTH = Path("Lib/site-packages/000_telegram_like_sqlite_runtime.pth")
PTH_CONTENT = "import telegram_like_sqlite_runtime\n"
RUNTIME_SCHEMA = 2


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_plain_path(path: Path) -> None:
    """Refuse symlinks and Windows junctions before resolving a target."""
    for entry in (path, *path.parents):
        try:
            info = entry.lstat()
        except FileNotFoundError:
            continue
        attributes = getattr(info, "st_file_attributes", 0)
        if stat.S_ISLNK(info.st_mode) or attributes & 0x400:
            raise ValueError(f"Runtime path contains a link or reparse point: {entry}")


def extract_verified_dll(archive: Path, destination: Path) -> None:
    if sha256(archive) != ARCHIVE_SHA256:
        raise ValueError("SQLite archive SHA256 mismatch")
    with zipfile.ZipFile(archive) as package:
        names = package.namelist()
        if sorted(names) != ["sqlite3.def", "sqlite3.dll"]:
            raise ValueError("Unexpected SQLite archive members")
        dll = package.read("sqlite3.dll")
    if hashlib.sha256(dll).hexdigest() != DLL_SHA256:
        raise ValueError("SQLite DLL SHA256 mismatch")
    with destination.open("xb") as output:
        output.write(dll)


def child_environment() -> dict[str, str]:
    environment = dict(os.environ)
    environment.pop("PYTHONHOME", None)
    environment.pop("PYTHONPATH", None)
    return environment


def configured_sqlite_extension() -> Path:
    prefix = Path(sys.base_prefix).resolve()
    extension = prefix / "DLLs/_sqlite3.pyd"
    if not extension.is_file():
        spec = importlib.util.find_spec("_sqlite3")
        if spec is None or spec.origin is None:
            raise ValueError("Configured CPython SQLite extension is unavailable")
        extension = Path(spec.origin)
    extension = extension.resolve()
    if extension.suffix.lower() != ".pyd" or not extension.is_relative_to(prefix):
        raise ValueError("Prepare using the configured interpreter's original stdlib extension")
    return extension


def configured_interpreter_files() -> dict[str, Path]:
    """Identify original installed files even when called from the owned venv."""
    prefix = Path(sys.base_prefix).resolve()
    executable = prefix / "python.exe"
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.GetModuleFileNameW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint]
    kernel.GetModuleFileNameW.restype = ctypes.c_uint
    buffer = ctypes.create_unicode_buffer(32768)
    if not kernel.GetModuleFileNameW(sys.dllhandle, buffer, len(buffer)):
        raise OSError(ctypes.get_last_error(), "Cannot identify configured CPython DLL")
    library = prefix / Path(buffer.value).name
    if not executable.is_file() or not library.is_file():
        raise ValueError("Configured base CPython executable/core DLL is unavailable")
    files = {"python.exe": executable, library.name: library}
    for name in ("python3.dll", "vcruntime140.dll", "vcruntime140_1.dll",
                 "vcruntime140_threads.dll"):
        source = prefix / name
        if source.is_file():
            files[name] = source
    return files


def base_dll_directories() -> list[str]:
    prefix = Path(sys.base_prefix).resolve()
    return [str(path.resolve()) for path in (prefix, prefix / "DLLs", prefix / "Library/bin")
            if path.is_dir()]


def bootstrap_source(directories: list[str]) -> str:
    # Keep the handles in a module for the process lifetime. The base installation
    # supplies its existing SSL/extension dependencies without a global PATH edit.
    return (
        "import os\nimport sys\n"
        "_DLL_HANDLES = [os.add_dll_directory(path) for path in "
        + repr(tuple(directories)) + "]\n"
        "sys.path.insert(0, os.path.dirname(__file__))\n"
    )


def verify_interpreter_files(target: Path, expected: dict[str, str]) -> None:
    configured = {name: sha256(path) for name, path in configured_interpreter_files().items()}
    if expected != configured:
        raise ValueError("Owned interpreter receipt differs from configured base files")
    for name, digest in expected.items():
        path = target / "Scripts" / name
        check_plain_path(path)
        if sha256(path) != digest:
            raise ValueError("Owned interpreter executable or DLL changed: " + name)


def inspect_runtime(target: Path) -> dict:
    """Inspect the actual fresh process; never replace an already loaded library."""
    program = r'''
import ctypes, json, os, sqlite3, ssl, sys, _sqlite3
from contextlib import closing
from pathlib import Path
with closing(sqlite3.connect(":memory:")) as connection:
    source = connection.execute("SELECT sqlite_source_id()").fetchone()[0]
    synchronous = connection.execute("PRAGMA synchronous").fetchone()[0]
kernel = ctypes.WinDLL("kernel32", use_last_error=True)
kernel.GetModuleFileNameW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint]
kernel.GetModuleFileNameW.restype = ctypes.c_uint
library = ctypes.WinDLL("sqlite3.dll")
buffer = ctypes.create_unicode_buffer(32768)
if not kernel.GetModuleFileNameW(library._handle, buffer, len(buffer)):
    raise OSError(ctypes.get_last_error(), "Cannot identify SQLite DLL")
python_buffer = ctypes.create_unicode_buffer(32768)
if not kernel.GetModuleFileNameW(sys.dllhandle, python_buffer, len(python_buffer)):
    raise OSError(ctypes.get_last_error(), "Cannot identify actual CPython DLL")
print(json.dumps(dict(pid=os.getpid(), python=str(Path(sys.executable).resolve()),
    prefix=str(Path(sys.prefix).resolve()), base_prefix=str(Path(sys.base_prefix).resolve()),
    cache_tag=sys.implementation.cache_tag, version=list(sys.version_info[:3]),
    extension=str(Path(_sqlite3.__file__).resolve()), library=str(Path(buffer.value).resolve()),
    python_library=str(Path(python_buffer.value).resolve()), ssl_imported=True,
    sqlite=sqlite3.sqlite_version, source_id=source, synchronous=synchronous)))
'''
    with subprocess.Popen(
        [str(target / "Scripts/python.exe"), "-I", "-c", program],
        env=child_environment(), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    ) as process:
        try:
            output, errors = process.communicate(timeout=60)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()
            raise
        if process.returncode:
            raise subprocess.CalledProcessError(process.returncode, process.args, output, errors)
        actual = json.loads(output)
        if actual.pop("pid") != process.pid:
            raise ValueError("Owned interpreter launches a different executing process PID")
    actual["process_identity_verified"] = True
    return actual


def verify_runtime(target: Path, expected: dict | None = None) -> dict:
    check_plain_path(target)
    marker_path = target / MARKER
    check_plain_path(marker_path)
    receipt = json.loads(marker_path.read_text(encoding="utf-8"))
    if expected is not None and receipt != expected:
        raise ValueError("Existing runtime belongs to a different interpreter or preparation")
    payload = target / PAYLOAD
    for path in (payload / "_sqlite3.pyd", payload / "sqlite3.dll", payload / "__init__.py",
                 target / PTH):
        check_plain_path(path)
    if receipt.get("schema") != RUNTIME_SCHEMA or receipt.get("target") != str(target):
        raise ValueError("Invalid runtime ownership marker")
    if sha256(payload / "sqlite3.dll") != DLL_SHA256:
        raise ValueError("Owned SQLite DLL changed")
    if sha256(payload / "_sqlite3.pyd") != receipt["extension_sha256"]:
        raise ValueError("Owned CPython SQLite extension changed")
    if receipt["extension_sha256"] != sha256(configured_sqlite_extension()):
        raise ValueError("Owned SQLite extension differs from configured base file")
    if receipt.get("pth") != PTH_CONTENT or (
        (target / PTH).read_text(encoding="utf-8") != PTH_CONTENT
    ):
        raise ValueError("Owned runtime import prefix changed")
    directories = base_dll_directories()
    bootstrap = bootstrap_source(directories)
    if receipt.get("dll_directories") != directories or (
        receipt.get("bootstrap_sha256") != hashlib.sha256(bootstrap.encode()).hexdigest()
        or (payload / "__init__.py").read_text(encoding="utf-8") != bootstrap
    ):
        raise ValueError("Owned runtime DLL bootstrap changed")
    verify_interpreter_files(target, receipt.get("interpreter_files", {}))
    actual = inspect_runtime(target)
    required = {
        "python": str(target / "Scripts/python.exe"), "prefix": str(target),
        "base_prefix": receipt["base_prefix"], "cache_tag": receipt["cache_tag"],
        "version": receipt["version"], "extension": str(payload / "_sqlite3.pyd"),
        "library": str(payload / "sqlite3.dll"), "sqlite": "3.51.3",
        "source_id": SOURCE_ID, "synchronous": 2,
        "python_library": str(target / "Scripts" / next(
            name for name in receipt["interpreter_files"]
            if name.startswith("python") and name.endswith(".dll") and name != "python3.dll"
        )),
        "ssl_imported": True, "process_identity_verified": True,
    }
    if actual != required:
        raise ValueError("Fresh process runtime identity does not match its owned receipt")
    return actual


def prepare_runtime(target: Path, archive: Path | None = None) -> dict:
    if sys.platform != "win32" or platform.machine().lower() not in {"amd64", "x86_64"}:
        raise ValueError("Managed SQLite runtime requires Windows x64 CPython")
    if sys.implementation.name != "cpython" or sys.maxsize <= 2**32:
        raise ValueError("Managed SQLite runtime requires 64-bit CPython")
    target = target.absolute()
    check_plain_path(target)
    target = target.resolve()
    base_prefix = Path(sys.base_prefix).resolve()
    extension = configured_sqlite_extension()
    if target.is_relative_to(base_prefix) or base_prefix.is_relative_to(target):
        raise ValueError("Runtime target must be separate from the configured Python installation")
    interpreter_files = configured_interpreter_files()
    directories = base_dll_directories()
    bootstrap = bootstrap_source(directories)
    receipt = dict(
        schema=RUNTIME_SCHEMA, target=str(target), base_prefix=str(base_prefix),
        cache_tag=sys.implementation.cache_tag, version=list(sys.version_info[:3]),
        extension_sha256=sha256(extension), archive_sha256=ARCHIVE_SHA256,
        dll_sha256=DLL_SHA256, source_id=SOURCE_ID, pth=PTH_CONTENT,
        interpreter_files={name: sha256(path) for name, path in interpreter_files.items()},
        dll_directories=directories, bootstrap_sha256=hashlib.sha256(bootstrap.encode()).hexdigest(),
    )
    if target.exists():
        return verify_runtime(target, receipt)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.mkdir(exist_ok=False)
    # Failed preparations remain visible; never clear an existing target automatically.
    (target / "preparation-started.json").write_text(
        json.dumps(receipt, indent=2) + "\n", encoding="utf-8",
    )
    venv.EnvBuilder(system_site_packages=True, with_pip=False, symlinks=False).create(target)
    # Windows' standard venv executable is a redirector. Copy the actual installed
    # interpreter solely into this new prefix so service readiness names its PID.
    for name, source in interpreter_files.items():
        shutil.copy2(source, target / "Scripts" / name)
    payload = target / PAYLOAD
    payload.mkdir(exist_ok=False)
    if archive is None:
        archive = target / "sqlite-official-3510300.zip"
        with urllib.request.urlopen(SQLITE_URL, timeout=60) as response:
            with archive.open("xb") as output:
                shutil.copyfileobj(response, output, length=1024 * 1024)
    extract_verified_dll(archive, payload / "sqlite3.dll")
    shutil.copy2(extension, payload / "_sqlite3.pyd")
    (payload / "__init__.py").write_text(bootstrap, encoding="utf-8", newline="\n")
    (target / PTH).write_text(PTH_CONTENT, encoding="utf-8", newline="\n")
    (target / MARKER).write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    result = verify_runtime(target, receipt)
    if sha256(extension) != receipt["extension_sha256"]:
        raise ValueError("Configured interpreter extension changed during preparation")
    if any(sha256(path) != receipt["interpreter_files"][name]
           for name, path in interpreter_files.items()):
        raise ValueError("Configured interpreter files changed during preparation")
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", type=Path, required=True)
    parser.add_argument("--archive", type=Path, help="Previously downloaded official pinned archive")
    parser.add_argument("--github-path", action="store_true")
    args = parser.parse_args()
    if args.github_path and (
        os.environ.get("GITHUB_ACTIONS") != "true" or not os.environ.get("GITHUB_PATH")
    ):
        parser.error("--github-path requires the GitHub Actions runner environment")
    result = prepare_runtime(args.target, args.archive)
    if args.github_path:
        scripts = str(Path(result["python"]).parent)
        if "\n" in scripts or "\r" in scripts:
            raise ValueError("Invalid interpreter path")
        with Path(os.environ["GITHUB_PATH"]).open("a", encoding="utf-8") as output:
            output.write(scripts + "\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
