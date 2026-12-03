"""Reference comparisons with explicit crop/scale and honest evidence accounting."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path

if __package__:
    from .validate_desktop_image_diff import PngImage, diff_images, read_image, _Image
else:
    from validate_desktop_image_diff import PngImage, diff_images, read_image, _Image


REPO = Path(__file__).resolve().parent.parent
DEFAULT_MAP = REPO / "docs/architecture/desktop-reference-map.json"


def crop_image(image: PngImage, *, x: int, y: int, width: int, height: int) -> PngImage:
    if x < 0 or y < 0 or width <= 0 or height <= 0:
        raise ValueError("crop must use non-negative origin and positive size")
    if x + width > image.width or y + height > image.height:
        raise ValueError(f"crop {x},{y},{width}x{height} exceeds source {image.width}x{image.height}")
    out = bytearray()
    for row in range(y, y + height):
        start = (row * image.width + x) * 4
        out.extend(image.rgba[start:start + width * 4])
    return PngImage(width, height, bytes(out))


def normalize_reference(image: PngImage, crop: dict, scale: float = 1.0) -> PngImage:
    cropped = crop_image(image, **crop)
    if scale == 1.0:
        return cropped
    if not 0 < scale <= 4:
        raise ValueError("reference_scale must be positive and bounded")
    width, height = cropped.width * scale, cropped.height * scale
    if width != int(width) or height != int(height):
        raise ValueError("declared reference scale must produce integral dimensions")
    if _Image is None:
        raise ValueError("declared reference scaling requires optional Pillow")
    source = _Image.frombytes("RGBA", (cropped.width, cropped.height), cropped.rgba)
    scaled = source.resize((int(width), int(height)), _Image.Resampling.BOX)
    return PngImage(scaled.width, scaled.height, scaled.tobytes())


def validate_capture_contract(entry: dict) -> None:
    if entry.get("alignment_status") not in (None, "verified", "unverified"):
        raise ValueError("unknown reference alignment status")
    if entry.get("alignment_status") != "verified":
        return
    plan = entry.get("capture", {})
    if not isinstance(plan, dict) or plan.get("surface") not in {"widget", "window", "drawer"}:
        raise ValueError("verified alignment requires a native capture surface")
    def size(value):
        if not isinstance(value, list) or len(value) != 2 or any(type(v) is not int or not 1 <= v <= 4096 for v in value):
            raise ValueError("native viewport requires two bounded integer dimensions")
        return value
    viewport = size(plan.get("viewport"))
    crop, scale = entry["crop"], entry.get("reference_scale", 1.0)
    if [crop["width"] * scale, crop["height"] * scale] != viewport:
        raise ValueError("native viewport differs from declared reference region")
    if plan["surface"] in {"window", "drawer"}:
        width, _ = size(plan.get("window_viewport")) if plan["surface"] == "drawer" else viewport
        left, third, info = plan.get("sidebar_width"), plan.get("third_width"), plan.get("info_visible")
        if type(info) is not bool or type(left) is not int or type(third) is not int:
            raise ValueError("splitter contract requires typed widths and visibility")
        if left < 260 or not 292 <= third <= 392 or width - left - (third + 2 if info else 1) < 380:
            raise ValueError("splitter contract violates source minimum widths")


def compare_map(mapping_path: Path, *, strict: bool = False, parity: bool = False,
                current: Path | None = None, only_states: set[str] | None = None) -> tuple[int, dict]:
    strict = strict or parity
    report = {"schema": "desktop-reference-audit/v1", "map": str(mapping_path.resolve()),
              "gate": "parity" if parity else "legacy-mapped-tolerance",
              "compared": 0, "skipped": 0, "failures": 0, "states": [],
              "unmapped_references": [], "accepted": False}
    if not mapping_path.is_file():
        report["result"] = "FAIL" if strict else "UNVERIFIED"
        report["issues"] = ["missing_reference_map"]
        print(f"Result: {report['result']} (reference map missing: {mapping_path})")
        return int(strict), report
    try:
        payload = json.loads(mapping_path.read_text(encoding="utf-8"))
        all_states = payload["states"]
        if not isinstance(all_states, list) or not all_states:
            raise ValueError("reference map contains no states")
        for entry in all_states:
            if not isinstance(entry, dict) or not all(key in entry for key in ("state", "generated", "reference", "crop", "thresholds")):
                raise ValueError("each state needs state/generated/reference/crop/thresholds")
            if not all(isinstance(entry[key], str) and entry[key] for key in ("state", "generated", "reference")):
                raise ValueError("state and image paths must be nonempty strings")
            validate_capture_contract(entry)
        names = [entry["state"] for entry in all_states]
        if len(set(names)) != len(names):
            raise ValueError("duplicate reference state names")
    except (ValueError, KeyError, TypeError) as exc:
        report.update(result="FAIL", issues=[f"invalid_map: {exc}"])
        print(f"Result: FAIL ({exc})")
        return 1, report
    base = mapping_path.parent
    mapped = {(base / entry["reference"]).resolve() for entry in all_states}
    reference_dir = (base / payload.get("reference_directory", ".")).resolve()
    inventory = [path.resolve() for path in reference_dir.glob("reference-*")
                 if path.suffix.lower() in {".png", ".jpg", ".jpeg"}]
    report["unmapped_references"] = sorted(path.name for path in inventory if path not in mapped)
    capture_directory = current.resolve() if current else (base / all_states[0]["generated"]).resolve().parent
    capture_manifest = capture_directory / "capture-manifest.json"
    require_provenance = bool(payload.get("require_capture_manifest"))
    provenance_missing = require_provenance and not capture_manifest.is_file()
    capture = {}
    if capture_manifest.is_file():
        try:
            capture = json.loads(capture_manifest.read_text(encoding="utf-8"))
            if not isinstance(capture, dict):
                raise ValueError("capture manifest is not an object")
            report["capture"] = capture
            if require_provenance and (capture.get("schema") != "desktop-capture/v1"
                    or not isinstance(capture.get("binary_sha256"), str) or len(capture["binary_sha256"]) != 64
                    or not isinstance(capture.get("source_hashes"), dict) or not capture["source_hashes"]
                    or not isinstance(capture.get("screenshots"), dict)):
                raise ValueError("capture manifest lacks required provenance")
            if require_provenance and payload.get("require_capture_map") and capture.get("reference_map_sha256") != hashlib.sha256(mapping_path.read_bytes()).hexdigest():
                raise ValueError("capture reference-map fingerprint no longer matches")
            if require_provenance and payload.get("require_current_source"):
                if capture.get("binary_stale_source") is not False:
                    raise ValueError("capture binary source freshness is unknown or stale")
                binary = Path(capture.get("binary", ""))
                if not binary.is_file() or hashlib.sha256(binary.read_bytes()).hexdigest() != capture["binary_sha256"]:
                    raise ValueError("capture binary is missing or changed")
                for relative, digest in capture["source_hashes"].items():
                    source = (REPO / relative).resolve()
                    if not source.is_relative_to(REPO.resolve()) or not source.is_file():
                        raise ValueError("capture source path is unavailable")
                    if hashlib.sha256(source.read_bytes()).hexdigest() != digest:
                        raise ValueError("capture source fingerprint no longer matches current code")
        except (ValueError, TypeError, KeyError, OSError) as exc:
            provenance_missing = require_provenance
            report["provenance_issue"] = str(exc)
            capture = {}
    if provenance_missing and "provenance_issue" not in report:
        report["provenance_issue"] = "required_capture_manifest_missing_or_invalid"
    selected = [entry for entry in all_states if only_states is None or entry["state"] in only_states]
    if not selected or (only_states and only_states - set(names)):
        report.update(result="FAIL", issues=["unknown_or_empty_state_selection"])
        print("Result: FAIL (unknown or empty state selection)")
        return 1, report
    report["selected_state_count"] = len(selected)
    report["total_mapped_states"] = len(all_states)
    report["scope"] = "selected-states" if only_states is not None else "all-mapped-states"
    cache: dict[Path, PngImage] = {}
    for entry in selected:
        state = entry["state"]
        generated = (current / Path(entry["generated"]).name if current else base / entry["generated"]).resolve()
        reference = (base / entry["reference"]).resolve()
        record = {"state": state, "generated": str(generated), "reference": str(reference)}
        report["states"].append(record)
        record["alignment_status"] = entry.get("alignment_status", "legacy-declared-crop")
        record["alignment_note"] = entry.get("alignment_note", "")
        if entry.get("alignment_status") == "unverified":
            report["skipped"] += 1
            record.update(result="UNVERIFIED", issue="unverified_reference_alignment")
            print(f"[UNVERIFIED] {state}: original modal/client surface alignment is not established")
            continue
        missing = [str(path) for path in (generated, reference) if not path.is_file()]
        if missing:
            report["skipped"] += 1
            record.update(result="UNVERIFIED", missing=missing)
            print(f"[UNVERIFIED] {state}: missing {', '.join(missing)}")
            continue
        if require_provenance:
            shot = capture.get("screenshots", {}).get(generated.name, {})
            if not isinstance(shot, dict) or shot.get("sha256") != hashlib.sha256(generated.read_bytes()).hexdigest():
                provenance_missing = True
                record["provenance_issue"] = "capture_image_hash_mismatch"
                report["provenance_issue"] = "capture_image_hash_mismatch"
        try:
            for path in (generated, reference):
                if path not in cache:
                    cache[path] = read_image(path)
            actual = cache[generated]
            expected = normalize_reference(cache[reference], entry["crop"], entry.get("reference_scale", 1.0))
            record.update(generated_size=[actual.width, actual.height], reference_size=[cache[reference].width, cache[reference].height],
                          normalized_size=[expected.width, expected.height], reference_scale=entry.get("reference_scale", 1.0))
            changed, changed_pct, avg_delta, max_delta = diff_images(actual, expected)
            thresholds = entry["thresholds"]
            maximum = thresholds.get("max_pixel_delta", thresholds.get("max_channel_delta"))
            changed_limit = float(thresholds["max_changed_pct"])
            average_limit = float(thresholds["max_avg_delta"])
            maximum = int(maximum)
            if not 0 <= changed_limit <= 100 or not 0 <= average_limit <= 1020 or not 0 <= maximum <= 1020:
                raise ValueError("invalid pixel-diff thresholds")
            if parity:
                changed_limit, average_limit, maximum = min(changed_limit, 0.02), min(average_limit, 0.5), min(maximum, 16)
            passed = changed_pct <= changed_limit and avg_delta <= average_limit and max_delta <= maximum
            record.update(result="PASS" if passed else "FAIL", changed_pixels=changed,
                          changed_pct=changed_pct, avg_pixel_delta=avg_delta, max_pixel_delta=max_delta,
                          limits={"max_changed_pct": changed_limit, "max_avg_delta": average_limit, "max_pixel_delta": maximum})
            report["compared"] += 1
            if not passed:
                report["failures"] += 1
            print(f"[diff] {state}: {actual.width}x{actual.height} changed={changed_pct:.4f}% avg_pixel_delta={avg_delta:.6f} max_pixel_delta={max_delta} {record['result']}")
        except (ValueError, KeyError, TypeError, OSError) as exc:
            report["failures"] += 1
            record.update(result="FAIL", issue=str(exc))
            print(f"[FAIL] {state}: {exc}")
    incomplete = provenance_missing or report["skipped"] > 0 or report["compared"] != len(selected)
    coverage_gap = parity and only_states is None and bool(report["unmapped_references"])
    report["accepted"] = not incomplete and not coverage_gap and report["failures"] == 0
    report["result"] = ("PASS_PARITY" if parity else "PASS_MAPPED") if report["accepted"] else (
        "FAIL" if report["failures"] or coverage_gap else "UNVERIFIED")
    if report["unmapped_references"]:
        print("[UNVERIFIED] unmapped originals: " + ", ".join(report["unmapped_references"]))
    print(f"Result: {report['result']} (compared={report['compared']} skipped={report['skipped']} failed={report['failures']}; {report['gate']}; {report['scope']})")
    if not parity:
        print("[note] Legacy mapped tolerances do not establish 1:1 UI parity; use --parity with complete reference coverage.")
    return int(strict and not report["accepted"]), report


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--map", type=Path, default=DEFAULT_MAP)
    parser.add_argument("--current", type=Path, help="explicit current capture directory")
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("--parity", action="store_true", help="tight original-reference parity; implies strict")
    parser.add_argument("--state", action="append", help="compare an explicitly selected state; never claims whole-map coverage")
    parser.add_argument("--report-json", type=Path)
    args = parser.parse_args()
    code, report = compare_map(args.map, strict=args.strict or os.environ.get("TELEGRAM_LIKE_STRICT_REFERENCE_MAP") == "1",
                               parity=args.parity, current=args.current,
                               only_states=set(args.state) if args.state else None)
    if args.report_json:
        args.report_json.parent.mkdir(parents=True, exist_ok=True)
        args.report_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return code


if __name__ == "__main__":
    raise SystemExit(main())
