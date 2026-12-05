"""Copy the pinned image-save check masks without re-encoding."""

import argparse
import hashlib
import io
import json
import subprocess
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / "client/src/app_desktop/assets/application/media_saved"
COMMIT = "bf4f714036f21c750d535dab199c811b3f9bfdd4"
HASHES = [
    "73663614ca6a03ac7f305eef02cb0f881754dd51505b8d040b71734e2cc25147",
    "889d278f990265868a66af1508e97b8ff9fb33da0546eacb1b84f89e3cafea54",
    "fa99c0df3bffa810232c102186d8dabf0566ebb7da1d3ba664b5ad30724f0cb2",
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-root", type=Path, required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    assert (
        subprocess.check_output(
            ["git", "-C", str(args.reference_root), "rev-parse", "HEAD"], text=True
        ).strip()
        == COMMIT
    )
    prepared, records = {}, []
    for scale, digest in enumerate(HASHES, 1):
        name = "save_check" + ("" if scale == 1 else f"@{scale}x") + ".png"
        source = "Telegram/Resources/icons/mediaview/" + name
        data = subprocess.check_output(
            ["git", "-C", str(args.reference_root), "show", COMMIT + ":" + source]
        )
        assert hashlib.sha256(data).hexdigest() == digest
        assert Image.open(io.BytesIO(data)).size == (22 * scale, 18 * scale)
        prepared[name] = data
        records.append(
            dict(
                path=name,
                sha256=digest,
                source_path=source,
                scale=scale,
                pixel_size=[22 * scale, 18 * scale],
            )
        )
    manifest = dict(
        schema=1,
        source_commit=COMMIT,
        license="GPL-3.0",
        assets=records,
        source_style="Telegram/SourceFiles/media/view/media_view.style",
        source_widget="Telegram/SourceFiles/media/view/media_view_overlay_widget.cpp",
        source_palette="Telegram/lib_ui/ui/colors.palette",
        source_strings="Telegram/Resources/langs/lang.strings",
        scope="Image quick download only; explicit SaveAs and Ask use a separate source path.",
        metrics=dict(
            check=[22, 18],
            check_position=[23, 21],
            padding=[55, 19, 29, 20],
            font_px=16,
            radius=9,
            show_ms=200,
            hold_ms=2000,
            hide_ms=2500,
        ),
    )
    prepared["manifest.json"] = (json.dumps(manifest, indent=2) + "\n").encode()
    for name, data in prepared.items():
        path = TARGET / name
        if args.verify_only:
            assert path.read_bytes() == data, name
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
    print(
        "Verified3 exact image-save masks and component provenance"
        if args.verify_only
        else "Imported3 exact image-save masks and component provenance"
    )


if __name__ == "__main__":
    main()
