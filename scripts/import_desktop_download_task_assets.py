"""Import the nine Downloads icons from the pinned upstream source tree."""

import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import subprocess

from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / "client/src/app_desktop/assets/application/downloads"
REFERENCE_COMMIT = "bf4f714036f21c750d535dab199c811b3f9bfdd4"
ICON_GROUPS = (
    (
        "info_empty",
        "info/info_media_file_empty",
        None,
        (
            "77fa7ae42b15c6f249f3ae81b9671b9d7c303b9bd4845ecad9421ea36fe40f15",
            "c3c030e1c6e3190b8377cc5612da878f01fc3f8989ac5cf18fe38db475e91726",
            "881f8414220aecd2ddceb007f6284957b36414a339428303a22e37aeab6afb70",
        ),
    ),
    (
        "file_cancel",
        "history_file_cancel",
        32,
        (
            "39519c25bdc4338c5a6eb2800383d97d8582e0587808a0fdba00621843a9c674",
            "5f70f7daffeca90010f6b57bc2442b8057446cda5de858464039350bb8169abb",
            "c05d1e4224a8d5cdf2b6075a2d3fff59bd137eb990d79de3a9a0170b19824592",
        ),
    ),
    (
        "menu_cancel",
        "menu/cancel",
        24,
        (
            "fb87eff6141ad131a603fcd05b6a0786a013673c4f80279b4ecb8305ab149b4d",
            "aadc0c7ad59d64923489dfa2d6965a6440c315153d00d6b6462b539bbab168bf",
            "3874c1a01f2818e00f2bab7859ed925fa9d8901c5a723b2dcc944918069e6126",
        ),
    ),
)


def read_reference_files(reference_root: Path) -> dict[str, bytes]:
    git = ["git", "-C", str(reference_root)]
    head = subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip()
    if head != REFERENCE_COMMIT:
        raise ValueError(f"Reference checkout must be at {REFERENCE_COMMIT}")

    files: dict[str, bytes] = {}
    records: list[dict[str, str]] = []
    for name, source_name, base_size_px, digests in ICON_GROUPS:
        for scale, digest in enumerate(digests, start=1):
            suffix = "" if scale == 1 else f"@{scale}x"
            target_path = f"icons/{name}{suffix}.png"
            source_path = f"Telegram/Resources/icons/{source_name}{suffix}.png"
            content = subprocess.check_output([*git, "show", f"{REFERENCE_COMMIT}:{source_path}"])
            if sha256(content).hexdigest() != digest:
                raise ValueError(f"Unexpected contents for {source_path}")
            if base_size_px is not None:
                expected_size = (base_size_px * scale, base_size_px * scale)
                with Image.open(io.BytesIO(content)) as image:
                    if image.size != expected_size:
                        raise ValueError(f"Unexpected dimensions for {source_path}")
            files[target_path] = content
            records.append({"path": target_path, "sha256": digest, "source_path": source_path})

    manifest = {
        "schema": 1,
        "source_commit": REFERENCE_COMMIT,
        "license": "GPL-3.0",
        "assets": records,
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
                    raise ValueError(f"Downloads asset differs from the reference: {name}")
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(content)
    except (OSError, subprocess.CalledProcessError, ValueError) as error:
        parser.error(str(error))

    print(f"Verified {len(files) - 1} Downloads icons against the pinned source.")


if __name__ == "__main__":
    main()
