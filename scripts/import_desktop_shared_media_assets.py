"""Import or verify the pinned native music and GIF profile masks."""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import subprocess
from pathlib import Path


PIN = "bf4f714036f21c750d535dab199c811b3f9bfdd4"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args()
    commit = subprocess.check_output(
        ["git", "-C", str(args.source), "rev-parse", "HEAD"], text=True,
    ).strip()
    if commit != PIN:
        raise SystemExit("Expected the pinned Telegram Desktop 7.4.4 reference")
    destination = Path(__file__).resolve().parents[1] / "client/src/app_desktop/assets/application/shared_media"
    files = {}
    contents = {}
    for name, original in (("music", "info_media_audio"), ("gifs", "info_media_gif")):
        for scale in (1, 2, 3):
            suffix = (f"@{scale}x" if scale > 1 else "") + ".png"
            relative = Path("Telegram/Resources/icons/info") / (original + suffix)
            data = (args.source / relative).read_bytes()
            if data[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">II", data[16:24]) != (32 * scale, 32 * scale):
                raise SystemExit(f"Unexpected native profile mask: {relative}")
            filename = name + suffix
            contents[filename] = data
            files[filename] = {"source": relative.as_posix(), "sha256": hashlib.sha256(data).hexdigest()}
    contents["manifest.json"] = (json.dumps({
        "repository": "https://github.com/telegramdesktop/tdesktop", "commit": PIN,
        "consumer": "desktop shared-media profile rows", "files": files,
    }, indent=2) + "\n").encode("utf-8")
    contents["NOTICE.txt"] = (
        "Original Telegram Desktop music and GIF profile masks, copied without modification.\n"
        "Copyright Telegram Desktop contributors; GPL-3.0 with OpenSSL exception.\n"
        "See the repository LICENSE and manifest.json for exact source provenance.\n"
    ).encode("utf-8")
    if args.verify:
        for filename, data in contents.items():
            if not (destination / filename).is_file() or (destination / filename).read_bytes() != data:
                raise SystemExit(f"Native shared-media asset differs: {filename}")
        print("[ok] six native profile masks and source provenance match the pinned reference")
        return
    destination.mkdir(parents=True, exist_ok=True)
    for filename, data in contents.items():
        (destination / filename).write_bytes(data)


if __name__ == "__main__":
    main()
