"""Persistent tiny-fixture tests for honest desktop visual acceptance."""
from __future__ import annotations

from contextlib import redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import random
import struct
import sys
import tempfile
from unittest.mock import patch
import zlib

if __package__:
    from . import validate_desktop_image_diff as pixels
else:
    import validate_desktop_image_diff as pixels

if __package__:
    from . import validate_desktop_reference_map as references
else:
    import validate_desktop_reference_map as references

if __package__:
    from .validate_desktop_gui_smoke import validate_native_capture_geometry
else:
    from validate_desktop_gui_smoke import validate_native_capture_geometry



def png(path: Path, width: int, height: int, rgba: bytes) -> None:
    def chunk(kind: bytes, value: bytes) -> bytes:
        return struct.pack(">I", len(value)) + kind + value + struct.pack(">I", zlib.crc32(kind + value))
    rows = b"".join(b"\0" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def fixture_map(root: Path, **extras) -> Path:
    payload = {"states": [{"state": "fixture", "generated": "current.png", "reference": "reference.png",
                            "crop": {"x": 0, "y": 0, "width": 2, "height": 1},
                            "thresholds": {"max_changed_pct": 100, "max_avg_delta": 1020, "max_pixel_delta": 1020}}],
               **extras}
    path = root / "map.json"
    path.write_text(json.dumps(payload), encoding="utf-8")
    return path


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="desktop-visual-contracts-") as tmp:
        root = Path(tmp)
        with redirect_stdout(io.StringIO()) as output:
            code, report = references.compare_map(root / "missing-map.json", strict=True)
        assert code and not report["accepted"] and "PASS" not in output.getvalue()
        mapping = fixture_map(root)
        with redirect_stdout(io.StringIO()) as output:
            code, report = references.compare_map(mapping, strict=True)
        assert code and report["compared"] == 0 and report["skipped"] == 1 and "PASS" not in output.getvalue()
        with patch.object(sys, "argv", ["image-diff", "--current", str(root / "absent"), "--baseline", str(root / "baseline")]), \
                patch.dict(os.environ, {"TELEGRAM_LIKE_STRICT_IMAGE_DIFF": "1"}), redirect_stdout(io.StringIO()):
            assert pixels.main() != 0
        print("[ok ] strict missing map/images fail; zero comparisons never report PASS")

        native = {"schema": "native-qt-grab/v1", "device_pixel_ratio": 2,
                  "widget_logical_size": [20, 10], "capture_logical_size": [20, 10], "image_pixel_size": [40, 20]}
        validate_native_capture_geometry(native, [40, 20], [20, 10], 2)
        invalid_cases = [(native, [40, 20], 1),
                         ({**native, "device_pixel_ratio": 1, "image_pixel_size": [20, 10]}, [20, 10], 2),
                         ({**native, "widget_logical_size": [19, 10]}, [40, 20], 2),
                         ({**native, "device_pixel_ratio": float("nan")}, [40, 20], 2)]
        for geometry, physical, requested in invalid_cases:
            try:
                validate_native_capture_geometry(geometry, physical, [20, 10], requested)
            except ValueError:
                pass
            else:
                raise AssertionError("mismatched requested DPR or actual widget viewport accepted")
        print("[ok ] native grab rejects wrong DPR, wrong widget viewport and nonfinite scale")

        black = bytes([0, 0, 0, 255] * 2)
        near = bytes([1, 0, 0, 255, 0, 0, 0, 255])
        a, b = pixels.PngImage(2, 1, black), pixels.PngImage(2, 1, near)
        expected = pixels.diff_images(a, b)
        assert expected == (1, 50.0, 0.5, 1), expected
        with patch.object(pixels, "_np", None):
            assert pixels.diff_images(a, b) == expected
        assert pixels.diff_images(pixels.PngImage(1, 1, bytes(4)), pixels.PngImage(1, 1, bytes([255] * 4)))[3] == 1020
        assert len(pixels.DEFAULT_FILES) == 35 and len(set(pixels.DEFAULT_FILES)) == 35
        print("[ok ] float average, alpha and summed-RGBA metric remain exact with/without acceleration")

        generator = random.Random(42)
        raw = bytes(generator.randrange(256) for _ in range(7 * 5 * 4))
        image_path = root / "decoder.png"
        png(image_path, 7, 5, raw)
        fallback = pixels._read_png_stdlib(image_path)
        assert fallback.rgba == raw and pixels.read_png(image_path) == fallback
        with patch.object(pixels, "_Image", None):
            assert pixels.read_png(image_path) == fallback
        valid = image_path.read_bytes()
        damaged = bytearray(valid)
        damaged[-1] ^= 1
        kind_and_data = b"IENDx"
        bad_end = struct.pack(">I", 1) + kind_and_data + struct.pack(">I", zlib.crc32(kind_and_data) & 0xFFFFFFFF)
        for content in (bytes(damaged), valid[:-12], valid[:-12] + bad_end):
            image_path.write_bytes(content)
            for decoder in (pixels._read_png_stdlib, pixels.read_png):
                try:
                    decoder(image_path)
                except (ValueError, OSError, SyntaxError):
                    pass
                else:
                    raise AssertionError("corrupt/truncated PNG accepted")
        image_path.write_bytes(valid)
        print("[ok ] optional PNG acceleration matches dependency-free decoder byte for byte")

        png(root / "current.png", 2, 1, black)
        png(root / "reference.png", 2, 1, black)
        for limits in ((float("nan"), 0.5, 16), (0.02, float("nan"), 16),
                       (float("inf"), 0.5, 16), (-1, 0.5, 16), (101, 0.5, 16),
                       (0.02, 0.5, -1), (0.02, 1021, 16)):
            with redirect_stdout(io.StringIO()):
                assert pixels.validate(root, root, ("current.png",), *limits) == 1
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert not code and report["accepted"] and report["compared"] == 1
        png(root / "current.png", 1, 1, black[:4])
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert code and report["failures"] == 1
        png(root / "current.png", 2, 1, black)
        (root / "reference-unmapped.jpg").write_bytes(b"inventory-only")
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, parity=True)
        assert code and "reference-unmapped.jpg" in report["unmapped_references"]
        payload = json.loads(mapping.read_text())
        payload["states"][0]["alignment_status"] = "unverified"
        mapping.write_text(json.dumps(payload), encoding="utf-8")
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert code and report["compared"] == 0 and not report["accepted"]
        payload["states"][0].update(alignment_status="verified", capture={"surface": "widget", "viewport": [3, 1]})
        mapping.write_text(json.dumps(payload), encoding="utf-8")
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert code and report["result"] == "FAIL"
        mapping = fixture_map(root)
        print("[ok ] dimension mismatch and incomplete original coverage cannot pass parity")

        current, baseline = root / "new", root / "trusted"
        current.mkdir()
        baseline.mkdir()
        files = ("a.png", "b.png")
        for name in files:
            png(baseline / name, 2, 1, black)
        original = {name: (baseline / name).read_bytes() for name in files}
        png(current / "a.png", 2, 1, near)
        with redirect_stdout(io.StringIO()):
            assert pixels.update_baseline(current, baseline, files) != 0
        assert all((baseline / name).read_bytes() == content for name, content in original.items())
        png(current / "b.png", 2, 1, near)
        replace = os.replace
        def fail_second(source, destination):
            if Path(destination).name == "b.png":
                raise OSError("injected promotion failure")
            return replace(source, destination)
        with patch.object(pixels.os, "replace", fail_second), redirect_stdout(io.StringIO()):
            assert pixels.update_baseline(current, baseline, files) != 0
        assert all((baseline / name).read_bytes() == content for name, content in original.items())
        print("[ok ] incomplete inputs and mid-promotion failure preserve every trusted baseline image")

        mapping = fixture_map(root, require_capture_manifest=True)
        (root / "capture-manifest.json").write_text("{}", encoding="utf-8")
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert code and not report["accepted"], "empty provenance accepted"
        for malformed in ([], {"screenshots": []}, {"screenshots": None}):
            (root / "capture-manifest.json").write_text(json.dumps(malformed), encoding="utf-8")
            with redirect_stdout(io.StringIO()):
                code, report = references.compare_map(mapping, strict=True)
            assert code and not report["accepted"], "malformed provenance accepted"
        manifest = {"schema": "desktop-capture/v1", "binary": "fixture", "binary_sha256": "0" * 64,
                    "source_hashes": {"fixture": "0" * 64},
                    "screenshots": {"current.png": {"sha256": hashlib.sha256((root / "current.png").read_bytes()).hexdigest()}}}
        (root / "capture-manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert not code and report["accepted"]
        png(root / "current.png", 2, 1, near)
        png(root / "reference.png", 2, 1, near)
        with redirect_stdout(io.StringIO()):
            code, report = references.compare_map(mapping, strict=True)
        assert code and not report["accepted"], "stale screenshot hash accepted"
        print("[ok ] capture provenance must be structured and match current image bytes")

        if pixels._Image is not None:
            jpeg = root / "fixture.jpg"
            pixels._Image.new("RGB", (4, 2), (120, 40, 10)).save(jpeg)
            assert pixels.read_image(jpeg).width == 4
            uniform = pixels.PngImage(4, 2, bytes([120, 40, 10, 255]) * 8)
            normalized = references.normalize_reference(uniform, {"x": 0, "y": 0, "width": 4, "height": 2}, 0.5)
            assert (normalized.width, normalized.height, normalized.rgba) == (2, 1, bytes([120, 40, 10, 255]) * 2)
            print("[ok ] JPEG and declared layout scaling are supported explicitly")
        else:
            print("[skip] optional Pillow JPEG/scaling scenario unavailable")
    print("passed desktop visual contract scenarios; fixture evidence is not product pixel acceptance")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
