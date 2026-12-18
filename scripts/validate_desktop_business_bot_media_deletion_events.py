"""Supported-media deletion observations using the existing actual native deletion workflow."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_media_deletion_events import MEDIA_KINDS
from scripts.validate_desktop_business_bot_deletion_events import run_case


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=(
        "normal", "read-only", "legacy", "config-save-failure", "own-only", "delete-save-failure"), default="normal")
    parser.add_argument("--media-kind", choices=MEDIA_KINDS, required=True)
    args = parser.parse_args()
    run_case(args, media_kind=args.media_kind)


if __name__ == "__main__":
    main()
