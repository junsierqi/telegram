"""Import unchanged Telegram Desktop 7.4.4 conference confirmation masks."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
COMMIT = "bf4f714036f21c750d535dab199c811b3f9bfdd4"
TARGET = ROOT / "client/src/app_desktop/assets/application/controls"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-root", type=Path, required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    revision = subprocess.check_output(
        ["git", "-C", str(args.reference_root), "rev-parse", "HEAD"], text=True,
    ).strip()
    if revision != COMMIT:
        parser.error("The reference must be the pinned Telegram Desktop 7.4.4 commit")
    assets = []
    for suffix in ("", "@2x", "@3x"):
        name = f"group_call_logo{suffix}.png"
        source = f"Telegram/Resources/icons/calls/{name}"
        content = subprocess.check_output(["git", "-C", str(args.reference_root), "show", f"{COMMIT}:{source}"])
        if args.verify_only:
            assert (TARGET / name).read_bytes() == content, name
        else:
            (TARGET / name).write_bytes(content)
        assets.append({"path": name, "source": source, "sha256": hashlib.sha256(content).hexdigest()})
    manifest = json.dumps({"commit": COMMIT, "license": "GPL-3.0-or-later", "assets": assets}, indent=2) + "\n"
    path = TARGET / "conference.json"
    if args.verify_only:
        assert path.read_text(encoding="utf-8") == manifest
    else:
        path.write_text(manifest, encoding="utf-8", newline="\n")
    print("[ok] conference masks match the pinned upstream bytes at all three scales")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
