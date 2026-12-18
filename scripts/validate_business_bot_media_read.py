"""Supported-media MarkAsRead using the established canonical read verification."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_media_deletion_events import MEDIA_KINDS
from scripts.validate_business_bot_read import verify_lost_ack, verify_store


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": [], "lost_ack": {}, "sdk_sha256": (
        hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None)}
    for kind in MEDIA_KINDS:
        directory = args.evidence_dir / kind
        directory.mkdir()
        for store in ("memory", "json", "sqlite"):
            proof["stores"].append(verify_store(
                store, directory / store, args.sdk_binary, media_kind=kind))
            print("[ok] supported-media MarkAsRead", kind, store, flush=True)
        proof["lost_ack"][kind] = verify_lost_ack(directory / "lost-ack", media_kind=kind)
        (args.evidence_dir / "partial-proof.json").write_text(
            json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    proof["boundary"] = (
        "Actual TCP and supplied Qt-free SDK; three stores and distinct JSON/SQLite service PIDs. "
        "Named supported media/registry/Premium/clock/fault/barrier fixtures, not native or stage acceptance.")
    (args.evidence_dir / "proof.json").write_text(
        json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
