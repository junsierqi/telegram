"""Verify actual native language UI and process replacement through trusted Python TLS."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import validate_desktop_language_packs as native
from scripts.validate_portable_tls import certificates


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    if sys.platform not in {"linux", "darwin"}:
        print(f"SKIP_PLATFORM ({sys.platform}) — portable TLS native UI requires Linux/macOS")
        return 0
    binary = args.binary.resolve()
    qt_bin = args.qt_bin.resolve()
    if not binary.is_file() or not qt_bin.is_dir():
        parser.error("Built desktop executable and Qt runtime directory are required")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    tls_files = certificates(evidence / "owned-certificate")
    environment = {**os.environ, "SSL_CERT_FILE": str(tls_files[0]), "QT_QPA_PLATFORM": "offscreen",
                   "QT_SCALE_FACTOR": "1", "PYTHONIOENCODING": "utf-8"}
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    rows = []
    try:
        for storage in ("json", "sqlite"):
            for theme in ("light", "dark"):
                proof = native.verify_case(binary, evidence, storage, "public-success", theme,
                                           environment, "6.11.3", tls_files)
                assert proof["witness"]["verified_tls"]
                assert proof["witness"]["service_kind"] == "actual-no-seed-main-cli"
                assert proof["witness"]["durable_zero_accounts_sessions_reloaded"]
                command = proof["report"]["public_command"]
                assert "--tls" in command and "--tls-insecure" not in command
                assert proof["report"]["restart"] is not None
                rows.append(proof)
        (evidence / "verification.json").write_text(json.dumps({
            "passed": True, "platform": sys.platform, "cases": rows,
            "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
            "boundary": "Actual native welcome/picker/Core/Python trusted TLS, four real "
                        "replacement workflows and JSON/SQLite zero-account reload. Published "
                        "translations are owned fixtures; not full UI, system/install or stage acceptance.",
        }, indent=2) + "\n", encoding="utf-8")
        return 0
    finally:
        tls_files[1].unlink(missing_ok=True)


if __name__ == "__main__":
    raise SystemExit(main())
