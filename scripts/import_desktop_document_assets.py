"""Import the pinned icon for an ordinary document saved on disk."""

import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import subprocess

from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / "client/src/app_desktop/assets/application/documents"
REFERENCE_COMMIT = "bf4f714036f21c750d535dab199c811b3f9bfdd4"
ICON_DIGESTS = (
    "bfb5f09f45315d75795b69c442c17d4b285c4b07b0ab90a35d258c832b1a6b89",
    "cf1d612cca210153116f57d913d5d34067b413320f27114bee5836b2085f4f74",
    "cb5e81e8db2ed36ed05cb91f4e582bebc45e7473285e7a360e941655a28b091d",
)


def read_reference_files(reference_root: Path) -> dict[str, bytes]:
    git = ["git", "-C", str(reference_root)]
    head = subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip()
    if head != REFERENCE_COMMIT:
        raise ValueError(f"Reference checkout must be at {REFERENCE_COMMIT}")
    files: dict[str, bytes] = {}
    records: list[dict[str, str | int | list[int]]] = []
    for scale, digest in enumerate(ICON_DIGESTS, start=1):
        suffix = "" if scale == 1 else f"@{scale}x"
        name = f"history_file_document{suffix}.png"
        source_path = f"Telegram/Resources/icons/{name}"
        content = subprocess.check_output([*git, "show", f"{REFERENCE_COMMIT}:{source_path}"])
        if sha256(content).hexdigest() != digest:
            raise ValueError(f"Unexpected contents for {source_path}")
        size_px = 32 * scale
        with Image.open(io.BytesIO(content)) as image:
            if image.size != (size_px, size_px):
                raise ValueError(f"Unexpected dimensions for {source_path}")
        files[name] = content
        records.append({
            "path": name,
            "sha256": digest,
            "source_path": source_path,
            "scale": scale,
            "pixel_size": [size_px, size_px],
        })
    manifest = {
        "schema": 1,
        "source_commit": REFERENCE_COMMIT,
        "license": "GPL-3.0",
        "assets": records,
        "source_style": "Telegram/SourceFiles/ui/chat/chat_style.style",
        "source_widget": "Telegram/SourceFiles/history/view/media/history_view_document.cpp",
        "scope": "Loaded ordinary unthumbed document glyph only; no transfer, audio or media-state claim.",
        "metrics": {"glyph": [32, 32], "circle": [44, 44], "inset": [6, 6]},
    }
    files["manifest.json"] = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
    return files


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-root", type=Path, required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()

    try:
        files = read_reference_files(args.reference_root)
        for name, content in files.items():
            path = TARGET / name
            if args.verify_only:
                if path.read_bytes() != content:
                    raise ValueError(f"Document asset differs from the reference: {name}")
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(content)
    except (OSError, subprocess.CalledProcessError, ValueError) as error:
        parser.error(str(error))

    print(f"Verified {len(files) - 1} document icons against the pinned source.")


if __name__ == "__main__":
    main()
