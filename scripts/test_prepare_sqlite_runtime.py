"""Offline rejection checks for the explicit runtime preparation boundary."""

from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import prepare_sqlite_runtime as runtime


class RuntimeOwnershipTests(unittest.TestCase):
    def test_untrusted_archive_creates_no_executable(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "untrusted.zip"
            archive.write_bytes(b"untrusted fixture, never a runtime")
            destination = root / "sqlite3.dll"
            with self.assertRaisesRegex(ValueError, "archive SHA256"):
                runtime.extract_verified_dll(archive, destination)
            self.assertFalse(destination.exists())

    @unittest.skipUnless(sys.platform == "win32", "Windows runtime ownership")
    def test_foreign_existing_target_remains_untouched(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "foreign"
            target.mkdir()
            sentinel = target / "keep.txt"
            sentinel.write_bytes(b"existing user content")
            with self.assertRaises(FileNotFoundError):
                runtime.prepare_runtime(target)
            self.assertEqual(sentinel.read_bytes(), b"existing user content")
            self.assertEqual(list(target.iterdir()), [sentinel])

    def test_unsupported_architecture_creates_no_target(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "unused"
            with patch.object(runtime.platform, "machine", return_value="arm64"):
                with self.assertRaisesRegex(ValueError, "Windows x64"):
                    runtime.prepare_runtime(target)
            self.assertFalse(target.exists())

    @unittest.skipUnless(sys.platform == "win32", "Windows reparse point")
    def test_junction_target_is_rejected_before_writing(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            foreign = root / "foreign"
            foreign.mkdir()
            junction = root / "junction"
            result = subprocess.run(
                ["cmd", "/c", "mklink", "/J", str(junction), str(foreign)],
                capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            try:
                with self.assertRaisesRegex(ValueError, "reparse"):
                    runtime.prepare_runtime(junction / "runtime")
                self.assertEqual(list(foreign.iterdir()), [])
            finally:
                os.rmdir(junction)

    def test_changed_import_prefix_is_rejected_before_execution(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary).resolve()
            payload = target / runtime.PAYLOAD
            payload.mkdir(parents=True)
            (payload / "sqlite3.dll").write_bytes(b"fixture dll")
            (payload / "_sqlite3.pyd").write_bytes(b"fixture extension")
            (target / runtime.PTH).write_text("raise RuntimeError('must not execute')\n")
            receipt = dict(schema=runtime.RUNTIME_SCHEMA, target=str(target),
                           extension_sha256=runtime.sha256(payload / "_sqlite3.pyd"),
                           pth="original prefix\n")
            (target / runtime.MARKER).write_text(json.dumps(receipt), encoding="utf-8")
            with patch.object(runtime, "DLL_SHA256", runtime.sha256(payload / "sqlite3.dll")):
                with patch.object(runtime, "configured_sqlite_extension", return_value=payload / "_sqlite3.pyd"):
                    with patch.object(runtime, "inspect_runtime") as inspect:
                        with self.assertRaisesRegex(ValueError, "import prefix"):
                            runtime.verify_runtime(target)
                        inspect.assert_not_called()

    def test_changed_interpreter_receipt_is_rejected_before_execution(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary).resolve()
            receipt = dict(schema=runtime.RUNTIME_SCHEMA, target=str(target), cache_tag="different-ABI")
            (target / runtime.MARKER).write_text(json.dumps(receipt), encoding="utf-8")
            with patch.object(runtime, "inspect_runtime") as inspect:
                with self.assertRaisesRegex(ValueError, "different interpreter"):
                    runtime.verify_runtime(target, dict(receipt, cache_tag="expected-ABI"))
                inspect.assert_not_called()

    def test_changed_dll_is_rejected_before_execution(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary).resolve()
            payload = target / runtime.PAYLOAD
            payload.mkdir(parents=True)
            (payload / "sqlite3.dll").write_bytes(b"changed library")
            receipt = dict(schema=runtime.RUNTIME_SCHEMA, target=str(target))
            (target / runtime.MARKER).write_text(json.dumps(receipt), encoding="utf-8")
            with patch.object(runtime, "inspect_runtime") as inspect:
                with self.assertRaisesRegex(ValueError, "DLL changed"):
                    runtime.verify_runtime(target)
                inspect.assert_not_called()

    def test_legacy_redirector_receipt_is_not_migrated(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary).resolve()
            marker = target / runtime.MARKER
            old = json.dumps(dict(schema=1, target=str(target))).encode()
            marker.write_bytes(old)
            with patch.object(runtime, "inspect_runtime") as inspect:
                with self.assertRaisesRegex(ValueError, "ownership marker"):
                    runtime.verify_runtime(target)
                inspect.assert_not_called()
            self.assertEqual(marker.read_bytes(), old)

    def test_interpreter_or_core_dll_tamper_is_refused(self) -> None:
        for changed in ("python.exe", "python313.dll"):
            with self.subTest(changed=changed), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                source = root / "configured"
                target = root / "owned"
                source.mkdir()
                (target / "Scripts").mkdir(parents=True)
                files = {}
                for name in ("python.exe", "python313.dll"):
                    data = ("trusted fixture " + name).encode()
                    path = source / name
                    path.write_bytes(data)
                    (target / "Scripts" / name).write_bytes(data)
                    files[name] = path
                expected = {name: runtime.sha256(path) for name, path in files.items()}
                (target / "Scripts" / changed).write_bytes(b"changed fixture")
                with patch.object(runtime, "configured_interpreter_files", return_value=files):
                    with self.assertRaisesRegex(ValueError, "executable or DLL changed"):
                        runtime.verify_interpreter_files(target, expected)

    def test_bootstrap_tamper_is_refused_before_execution(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary).resolve()
            payload = target / runtime.PAYLOAD
            payload.mkdir(parents=True)
            (payload / "sqlite3.dll").write_bytes(b"fixture dll")
            (payload / "_sqlite3.pyd").write_bytes(b"fixture extension")
            (payload / "__init__.py").write_text("raise RuntimeError('must not execute')\n")
            (target / runtime.PTH).write_text(runtime.PTH_CONTENT)
            directories = runtime.base_dll_directories()
            receipt = dict(schema=runtime.RUNTIME_SCHEMA, target=str(target), pth=runtime.PTH_CONTENT,
                extension_sha256=runtime.sha256(payload / "_sqlite3.pyd"),
                dll_directories=directories,
                bootstrap_sha256=hashlib.sha256(runtime.bootstrap_source(directories).encode()).hexdigest())
            (target / runtime.MARKER).write_text(json.dumps(receipt), encoding="utf-8")
            with patch.object(runtime, "DLL_SHA256", runtime.sha256(payload / "sqlite3.dll")):
                with patch.object(runtime, "configured_sqlite_extension", return_value=payload / "_sqlite3.pyd"):
                    with patch.object(runtime, "inspect_runtime") as inspect:
                        with self.assertRaisesRegex(ValueError, "DLL bootstrap changed"):
                            runtime.verify_runtime(target)
                        inspect.assert_not_called()


if __name__ == "__main__":
    unittest.main()
