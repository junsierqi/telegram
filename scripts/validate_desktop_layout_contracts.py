"""Check declared logical layouts; dimensions are separate from pixel parity."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

if __package__:
    from .validate_desktop_image_diff import read_png
else:
    from validate_desktop_image_diff import read_png

if __package__:
    from .validate_desktop_reference_map import validate_capture_contract
else:
    from validate_desktop_reference_map import validate_capture_contract

if __package__:
    from .validate_theme_tokens import parse_theme_block
else:
    from validate_theme_tokens import parse_theme_block

if __package__:
    from .validate_desktop_gui_smoke import validate_native_capture_geometry
else:
    from validate_desktop_gui_smoke import validate_native_capture_geometry


REPO = Path(__file__).resolve().parent.parent


def contrast(first: str, second: str) -> float:
    def luminance(color: str) -> float:
        channels = [int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)]
        channels = [v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in channels]
        return sum(v * weight for v, weight in zip(channels, (0.2126, 0.7152, 0.0722)))
    values = sorted((luminance(first), luminance(second)))
    return (values[1] + 0.05) / (values[0] + 0.05)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--map", type=Path, default=REPO / "docs/architecture/desktop-reference-map.json")
    parser.add_argument("--current", type=Path)
    args = parser.parse_args()
    mapping = json.loads(args.map.read_text(encoding="utf-8"))
    eligible = []
    unverified = []
    for state in mapping["states"]:
        validate_capture_contract(state)
        if state.get("alignment_status") == "verified":
            assert state["reference_scale"] == 0.5
            assert state["crop"]["y"] == 48
            assert state.get("alignment_trim_right_px", 0) in (0, 1)
            eligible.append(state)
        else:
            unverified.append(state["state"])
    assert len(eligible) == 26 and len(unverified) == 9, "update the declared review scope when adding real surfaces"
    print(f"[ok ] {len(eligible)} native logical layout contracts; {len(unverified)} surfaces remain UNVERIFIED")

    tokens = (REPO / "client/src/app_desktop/design_tokens.h").read_text(encoding="utf-8")
    for name in ("kLightTheme", "kDarkTheme"):
        theme = parse_theme_block(tokens, name)
        for endpoint in ("own_bubble_top", "own_bubble_bottom"):
            observed = contrast(theme["own_bubble_text"], theme[endpoint])
            assert observed >= 4.5, f"{name} outgoing body contrast {observed:.2f}:1 is insufficient"
    print("[ok ] light/dark outgoing body text contrasts with both actual theme endpoints")

    if args.current is None:
        print("[UNVERIFIED] source contracts only; provide --current for actual native capture dimensions")
        return 0
    capture = json.loads((args.current / "capture-manifest.json").read_text(encoding="utf-8"))
    assert capture["reference_map_sha256"] == hashlib.sha256(args.map.read_bytes()).hexdigest(), "stale capture map"
    assert capture["binary_stale_source"] is False and capture["settings_isolated"] is True
    for state in eligible:
        name = Path(state["generated"]).name
        path = args.current / name
        assert hashlib.sha256(path.read_bytes()).hexdigest() == capture["screenshots"][name]["sha256"]
        image = read_png(path)
        expected = state["capture"]["viewport"]
        record=capture["screenshots"][name]
        geometry_path=args.current/(path.stem+".geometry.json")
        assert hashlib.sha256(geometry_path.read_bytes()).hexdigest()==record["geometry_sha256"], f"{name}: geometry bytes changed"
        geometry=json.loads(geometry_path.read_text(encoding="utf-8"))
        assert geometry==record["native_geometry"], f"{name}: geometry sidecar differs from manifest"
        validate_native_capture_geometry(geometry,[image.width,image.height],expected)
        print(f"[ok ] {name}: native logical {expected[0]}x{expected[1]}, physical {image.width}x{image.height}, DPR{geometry['device_pixel_ratio']}")
    print("passed native layout contracts; pixel parity is not accepted by this dimension check")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
