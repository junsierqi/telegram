"""Copy the six original sticker-menu masks from the pinned UI reference."""
from pathlib import Path
import argparse
import hashlib
import json
import struct
import subprocess

PIN = "bf4f714036f21c750d535dab199c811b3f9bfdd4"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    args = parser.parse_args()
    commit = subprocess.check_output(["git", "-C", str(args.source), "rev-parse", "HEAD"], text=True).strip()
    if commit != PIN:
        raise SystemExit("Expected the pinned Telegram Desktop 7.4.4 reference")
    destination = Path(__file__).resolve().parents[1] / "client/src/app_desktop/assets/application/stickers"
    files = {}
    for name in ("favorite", "unfavorite"):
        for scale in (1, 2, 3):
            filename = name + (f"@{scale}x" if scale > 1 else "") + ".png"
            source = Path("Telegram/Resources/icons/menu") / filename
            data = (args.source / source).read_bytes()
            if data[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">II", data[16:24]) != (24 * scale, 24 * scale):
                raise SystemExit(f"Unexpected PNG canvas: {source}")
            files[filename] = {"source": source.as_posix(), "sha256": hashlib.sha256(data).hexdigest(), "bytes": data}
    destination.mkdir(parents=True, exist_ok=True)
    for filename, info in files.items():
        (destination / filename).write_bytes(info.pop("bytes"))
    (destination / "manifest.json").write_text(json.dumps({"repository": "https://github.com/telegramdesktop/tdesktop", "commit": PIN, "consumer": "native_sticker_panel.cpp context menu", "files": files}, indent=2) + "\n", encoding="utf-8")
    (destination / "NOTICE.txt").write_text("Original Telegram Desktop favorite/unfavorite grayscale masks, copied without modification.\nCopyright Telegram Desktop contributors; GPL-3.0 with OpenSSL exception.\nSee the repository LICENSE and manifest.json for exact source provenance.\n", encoding="utf-8")


if __name__ == "__main__":
    main()
