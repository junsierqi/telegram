"""Launch app_desktop and exercise the new Telegram-reference interactions.

This is intentionally GUI-level, not a store-only smoke:

- clicks the hamburger button
- verifies the account drawer opens
- verifies the drawer can close
- reopens the drawer and clicks Settings
- verifies the centered Settings modal opens and closes
- confirms the right profile panel is present
- captures login welcome / QR / phone reference states before the shell flow
- captures Settings General / Proxy settings / Edit proxy reference states
- captures main-empty-chat-list plus channel/user/group info panel reference states
- captures logged-in/no-network reference state
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import struct
from datetime import datetime, timezone
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

if __package__:
    from ._desktop_runtime import require_qt_core
else:
    from _desktop_runtime import require_qt_core

if __package__:
    from .validate_desktop_image_diff import DEFAULT_FILES
else:
    from validate_desktop_image_diff import DEFAULT_FILES
if __package__:
    from .desktop_capture_diagnostics import preserve_failed_capture
else:
    from desktop_capture_diagnostics import preserve_failed_capture


REPO = Path(__file__).resolve().parent.parent
LOCKED_ARTIFACTS = REPO / "artifacts" / "desktop-gui-smoke"


def _binary_candidates(stem: str) -> list[Path]:
    candidates: list[Path] = []
    for build in ("build-codex-verify", "build-ui-verify", "build-verify", "build-codex", "build", "build-local",
                  "build-macos", "build-linux", "build-wsl", "build-android"):
        for cfg in ("", "Debug", "Release"):
            for ext in ("", ".exe"):
                candidates.append(REPO / build / "client" / "src" / cfg / f"{stem}{ext}")
    return candidates


def validate_native_capture_geometry(geometry: dict, physical_size: list[int], logical_size: list[int], requested_dpr: float | None = None) -> None:
    ratio = geometry.get("device_pixel_ratio") if isinstance(geometry, dict) else None
    if (not isinstance(geometry, dict) or geometry.get("schema") != "native-qt-grab/v1"
            or type(ratio) not in (int, float) or not math.isfinite(ratio) or not 0 < ratio <= 4
            or geometry.get("capture_logical_size") != logical_size
            or geometry.get("widget_logical_size") != logical_size
            or geometry.get("image_pixel_size") != physical_size
            or physical_size != [math.floor(value * ratio + .5) for value in logical_size]):
        raise ValueError("native Qt physical pixels, widget/capture viewport and DPR disagree")
    if requested_dpr is not None and ratio != requested_dpr:
        raise ValueError("actual native DPR differs from the requested capture DPR")


def validate_shared_links_capture_state(state: dict) -> None:
    expected = {
        "schema": "shared-links-capture/v1",
        "validation_type": "fixture-only",
        "actor": "alice",
        "conversation": "ref_user_hello_blake",
        "profile_entry": "8 shared links",
        "profile_category": "links",
        "profile_entry_visible": True,
        "navigation_category": "links",
        "link_count": 8,
        "unique_fixture_links": 8,
        "original_fixture_restored": True,
    }
    if not isinstance(state, dict) or any(
        type(state.get(key)) is not type(value) or state.get(key) != value
        for key, value in expected.items()
    ):
        raise ValueError("shared-links capture lacks its owned native profile/navigation state")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale-factor", choices=("1", "2"), help="explicit native Qt display scale; screenshots retain physical pixels")
    parser.add_argument("--reference-map", type=Path, default=REPO / "docs/architecture/desktop-reference-map.json")
    parser.add_argument("--output-dir", type=Path, default=LOCKED_ARTIFACTS)
    parser.add_argument("--skip-diff", action="store_true", help="functional capture only; never claims pixel acceptance")
    parser.add_argument('--qt-bin', type=Path, default=os.environ.get('TELEGRAM_QT_BIN'), help='Qt SDK bin directory; overrides the legacy default')
    parser.add_argument('--expected-qt-version', help='Require matching compiled and loaded Qt versions')
    args = parser.parse_args()
    if args.qt_bin:
        try:
            require_qt_core(args.qt_bin)
        except AssertionError as error:
            parser.error(str(error))
    app_desktop = args.binary or next((p for p in _binary_candidates("app_desktop") if p.exists()), None)
    output_dir = args.output_dir.resolve()
    if output_dir == (REPO / "artifacts/desktop-reference-baseline").resolve():
        print("[FAIL] current captures cannot overwrite the trusted baseline directory")
        return 1
    if app_desktop is None or not app_desktop.is_file():
        print("[FAIL] app_desktop binary not found; build app_desktop first")
        return 1

    env = os.environ.copy()
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    # Windows offscreen uses the basic font database, not DirectWrite.
    fonts = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts"
    if env["QT_QPA_PLATFORM"] == "offscreen" and fonts.is_dir():
        env.setdefault("QT_QPA_FONTDIR", str(fonts))
    qt_bin = args.qt_bin or Path("C:/Qt/6.11.0/msvc2022_64/bin")
    if qt_bin.is_dir():
        env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        if args.qt_bin:
            env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            env["QML_IMPORT_PATH"] = str(qt_bin.parent / "qml")
    if args.scale_factor is not None:
        env["QT_SCALE_FACTOR"] = args.scale_factor
    env.setdefault("QT_SCALE_FACTOR", "1")
    env.setdefault("QT_AUTO_SCREEN_SCALE_FACTOR", "0")
    env.setdefault("QT_ENABLE_HIGHDPI_SCALING", "0")
    with tempfile.TemporaryDirectory(prefix="telegram-gui-smoke-") as tmp:
        try:
            result = subprocess.run(
                [
                    str(app_desktop),
                    "--gui-smoke",
                    "--smoke-theme", args.theme,
                    "--smoke-reference-map", str(args.reference_map.resolve()),
                    "--cache-file",
                    "",
                    "--smoke-save-dir",
                    tmp,
                ],
                cwd=str(REPO),
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=180 if env["QT_SCALE_FACTOR"] == "2" else 120,  # retain actual2x pixels, do not resize captures.
                env=env,
            )
        except subprocess.TimeoutExpired as error:
            output = error.stdout or b""
            output = output.decode("utf-8", errors="replace") if isinstance(output, bytes) else output
            output_dir.mkdir(parents=True, exist_ok=True)
            (output_dir / 'interaction.log').write_text(output, encoding='utf-8')
            preserve_failed_capture(tmp, output_dir, 'TIMEOUT')
            print(output)
            print("[FAIL] actual native capture timed out; no screenshots accepted")
            return 1
        print(result.stdout, end="")
        qt_match = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        qt_versions = {"compiled": qt_match.group(1), "runtime": qt_match.group(2)} if qt_match else None
        qt_verified = not args.expected_qt_version or bool(qt_match and qt_match.group(1) == qt_match.group(2) == args.expected_qt_version)
        if not qt_verified:
            print(f"[FAIL] expected compiled/loaded Qt {args.expected_qt_version}, observed {qt_versions}")
        output_dir.mkdir(parents=True, exist_ok=True)
        (output_dir / 'interaction.log').write_text(result.stdout, encoding='utf-8')
        if result.returncode != 0 or not qt_verified:
            preserve_failed_capture(tmp, output_dir, 'FAIL')
            print(f"[FAIL] app_desktop --gui-smoke exited {result.returncode}")
            return 1
        if "desktop gui smoke ok:" not in result.stdout:
            preserve_failed_capture(tmp, output_dir, 'FAIL')
            print("[FAIL] GUI smoke success marker missing")
            return 1
        state_path = Path(tmp) / "shared-links-state.json"
        try:
            validate_shared_links_capture_state(json.loads(state_path.read_text(encoding="utf-8")))
        except (OSError, ValueError, TypeError) as error:
            preserve_failed_capture(tmp, output_dir, "FAIL")
            print(f"[FAIL] shared-links native capture state: {error}")
            return 1
        shutil.copy2(state_path, output_dir / state_path.name)
        print("[ok ] fixture-only shared-links profile and navigation semantics")
        output_dir.mkdir(parents=True, exist_ok=True)
        expected = (
            "login-welcome.png",
            "login-qr.png",
            "login-phone.png",
            "main-empty-chat-list.png",
            "info-channel.png",
            "service-chat-info.png",
            "info-user.png",
            "info-group.png",
            "service-chat.png",
            "channel-pinned-unread.png",
            "group-autodelete-empty.png",
            "main-window.png",
            "account-drawer.png",
            "side-menu-overlay.png",
            "side-menu-empty-scrolled.png",
            "side-menu-empty-full.png",
            "settings-modal.png",
            "settings-general.png",
            "proxy-list.png",
            "proxy-edit.png",
            "profile-modal.png",
            "new-group-dialog.png",
            "new-channel-dialog.png",
            "contacts-dialog.png",
            "logined-no-network.png",
            "settings-general-tall.png",
            "chat-user-wide.png",
            "chat-user-mid.png",
            "chat-user-narrow.png",
            "info-user-add-contact.png",
            "add-contact-dialog.png",
            "info-user-shared-links.png",
            "info-channel-current.png",
            "info-user-current.png",
            "info-group-current.png",
        )
        if expected != DEFAULT_FILES:
            raise ValueError("capture and baseline state inventories disagree")
        for name in expected:
            shot = Path(tmp) / name
            if not shot.exists() or shot.stat().st_size < 1024:
                print(f"[FAIL] screenshot missing or too small: {shot}")
                return 1
            print(f"[ok ] screenshot {name}: {shot.stat().st_size} bytes")
            shutil.copy2(shot, output_dir / name)
        fixture_shots = {}
        for name in ('wallet-currency-pressed.png','wallet-menu.png','wallet-currency.png','wallet-currency-empty.png','wallet-how.png','wallet-overview.png','wallet-unsupported.png','wallet-unavailable.png','wallet-unreachable.png','native-editor-menu-runtime.png','native-standard-menu-runtime.png','native-icon-menu-runtime.png','document-download-runtime.png','bubble-groups-runtime.png','bubble-pending-runtime.png','bubble-failed-runtime.png','literal-message-runtime.png','bubble-footer-runtime.png','channel-pending-runtime.png','channel-failed-runtime.png','settings-row-pressed-runtime.png','settings-row-rest-runtime.png','checkbox-transition-runtime.png','checkbox-disabled-runtime.png','radio-transition-runtime.png','checkbox-pressed-runtime.png','help-link-hover-runtime.png','help-link-idle-runtime.png','menu-tooltip-negative-control.png','intro-next-ripple-runtime.png'):
            source = Path(tmp) / name
            if source.is_file():
                folder = output_dir / 'fixtures'
                folder.mkdir(exist_ok=True)
                shutil.copy2(source, folder / name)
                fixture_shots[name] = {'sha256': hashlib.sha256(source.read_bytes()).hexdigest(), 'validation_type': 'fixture-only; native Qt renderer, not a mapped reference page'}
                if name == 'menu-tooltip-negative-control.png':
                    fixture_shots[name]['scenario'] = 'negative control reproduces removed Menu tooltip property; not a historical product screenshot'
        try:
            commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=REPO, text=True).strip()
        except (OSError, subprocess.CalledProcessError):
            commit = "unavailable"
        inputs = [REPO / "client/src/CMakeLists.txt",
                  *sorted((REPO / "client/cmake").glob("*.cmake")),
                  *sorted((REPO / "third_party/qrcodegen").glob("*")),
                  *sorted((REPO / "client/src/countries").glob("*.inc")),
                  REPO / "client/src/app_desktop/assets/premium/catalog.json",
                  REPO / "client/src/app_desktop/assets/application/keys_legend/catalog.json",
                  *sorted((REPO / "client/src/app_desktop/assets/application/business").glob("*")),
                  REPO / "client/src/app_desktop/native_media_layout_cases.json",
                  *sorted((REPO / "client/src/app_desktop").glob("*.cpp")),
                  *sorted((REPO / "client/src/app_desktop").glob("*.h")),
                  *sorted((REPO / "client/src/backend").glob("*.h")),
                  *sorted((REPO / "client/src/app_desktop/assets/intro").glob("*.png")),
                  *sorted((REPO / "client/src/app_desktop/assets/native").rglob("*"))]
        source_hashes = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest()
                         for path in inputs if path.is_file()}
        stale_sources = [str(path.relative_to(REPO)) for path in inputs
                         if path.is_file() and path.stat().st_mtime_ns > app_desktop.stat().st_mtime_ns]
        if stale_sources:
            print("[UNVERIFIED] binary predates source inputs: " + ", ".join(stale_sources))
        shots = {}
        capture_plans = {Path(item["generated"]).name: item["capture"] for item in json.loads(args.reference_map.read_text(encoding="utf-8"))["states"]}
        for name in expected:
            path = output_dir / name
            width, height = struct.unpack(">II", path.read_bytes()[16:24])
            geometry_path = Path(tmp) / (Path(name).stem + ".geometry.json")
            geometry = json.loads(geometry_path.read_text(encoding="utf-8"))
            validate_native_capture_geometry(geometry, [width, height], capture_plans[name]["viewport"],
                                             float(args.scale_factor) if args.scale_factor is not None else None)
            shutil.copy2(geometry_path, output_dir / geometry_path.name)
            shots[name] = {"width": width, "height": height, "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                           "native_geometry": geometry, "geometry_sha256": hashlib.sha256(geometry_path.read_bytes()).hexdigest()}
        manifest = {"schema": "desktop-capture/v1", "captured_at_utc": datetime.now(timezone.utc).isoformat(),
                    "binary": str(app_desktop.resolve()), "binary_sha256": hashlib.sha256(app_desktop.read_bytes()).hexdigest(),
                    "source_commit": commit, "source_hashes": source_hashes,
                    "capture_runner_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                    "binary_stale_source": bool(stale_sources), "newer_source_inputs": stale_sources,
                    "qt_versions": qt_versions, "expected_qt_version": args.expected_qt_version, "qt_bin": str(qt_bin.resolve()) if qt_bin.is_dir() else None, "qt_platform": env.get("QT_QPA_PLATFORM"), "qt_scale_factor": env.get("QT_SCALE_FACTOR"),
                    "requested_native_dpr": float(args.scale_factor) if args.scale_factor is not None else None,
                    "theme": args.theme, "font_directory": env.get("QT_QPA_FONTDIR"),
                    "reference_map_sha256": hashlib.sha256(args.reference_map.read_bytes()).hexdigest(),
                    "settings_isolated": True, "native_frame_included": False, "screenshots": shots, "fixture_screenshots": fixture_shots}
        manifest["fixture_state_receipts"] = {
            state_path.name: {
                "sha256": hashlib.sha256(state_path.read_bytes()).hexdigest(),
                "validation_type": "fixture-only",
            }
        }
        (output_dir / "capture-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        if args.skip_diff:
            print("[UNVERIFIED] pixel comparison explicitly skipped; functional capture only")
            print("passed 1/1 functional GUI smoke; no visual acceptance claim")
            return 0
        diff = subprocess.run(
            [sys.executable, "scripts/validate_desktop_image_diff.py", "--current", str(output_dir)],
            cwd=str(REPO),
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=30,
            env=env,
        )
        print(diff.stdout, end="")
        if diff.returncode != 0:
            print(f"[FAIL] desktop image diff exited {diff.returncode}")
            return 1
    print("passed 1/1")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
