"""Verify real Saved group pages, isolated history and navigation in the desktop window."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import validate_saved_message_groups as scenario
from scripts.validate_connection_resume import Peer


def verify_desktop(args: argparse.Namespace, endpoint: tuple, manifest_file: Path,
                   evidence: Path) -> None:
    manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    notes = next(group for group in manifest["groups"] if group["kind"] == "notes")
    # Retain actual send receipts independently so the native model must page past 50.
    with Peer(endpoint) as carol:
        carol.login("carol")
        for index in range(55):
            time.sleep(0.21)  # Respect the real 5/s message_send token bucket.
            message = scenario.send(carol, manifest["conversation_id"], f"Saved notes page {index}")
            notes["message_ids"].append(message["message_id"])
    (evidence / "saved-groups-input.json").write_text(
        json.dumps(manifest, ensure_ascii=False), encoding="utf-8"
    )
    preferences = evidence / "Telegram-like"
    preferences.mkdir(exist_ok=False)
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    environment = dict(os.environ)
    environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM"] = args.platform
    environment["QT_FORCE_STDERR_LOGGING"] = "1"
    environment["QT_SCALE_FACTOR"] = "1"
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    command = [
        str(args.binary.resolve()), "--ui-saved-groups-smoke", "--host", str(endpoint[0]),
        "--port", str(endpoint[1]), "--user", "carol", "--password", "carol_pw",
        "--device", "saved-groups-desktop", "--conversation", manifest["conversation_id"],
        "--cache-file", "", "--smoke-save-dir", str(evidence),
    ]
    stopped = threading.Event()
    failures = []

    def send_live_note() -> None:
        try:
            ready = evidence / "saved-live-refresh-ready.txt"
            deadline = time.monotonic() + 120
            while not ready.exists() and not stopped.wait(0.025):
                if time.monotonic() >= deadline:
                    raise AssertionError("Actual desktop never requested the live Saved mutation")
            if stopped.is_set():
                return
            with Peer(endpoint) as writer:
                writer.login("carol")
                message = scenario.send(writer, manifest["conversation_id"], "Live note while browsing older Saved history")
            temporary = evidence / "saved-live-refresh-receipt.tmp"
            temporary.write_text(json.dumps(message), encoding="utf-8")
            temporary.replace(evidence / "saved-live-refresh-receipt.json")
        except (AssertionError, OSError, ValueError) as error:
            failures.append(type(error).__name__ + ": " + str(error))

    writer_thread = threading.Thread(target=send_live_note, name="owned-saved-live-writer")
    writer_thread.start()
    try:
        result = subprocess.run(
            command, cwd=ROOT, env=environment, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=120, check=False,
        )
    except subprocess.TimeoutExpired as error:
        output = "".join(
            part.decode("utf-8", errors="replace") if isinstance(part, bytes) else part or ""
            for part in (error.stdout, error.stderr)
        )
        (evidence / "desktop-timeout.log").write_text(output, encoding="utf-8")
        raise
    finally:
        stopped.set()
        writer_thread.join(6)
        (evidence / "live-writer-errors.json").write_text(json.dumps(failures), encoding="utf-8")
        assert not writer_thread.is_alive(), "Owned Saved writer did not finish"
    (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    assert not failures, failures
    assert result.returncode == 0, (result.stdout + result.stderr)[-6000:]
    version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout + result.stderr)
    assert version and version.groups() == (args.expected_qt_version, args.expected_qt_version)
    assert "Actual native Saved groups list/bubbles/paging/back/source/sync isolation/context passed" in result.stdout
    frames = sorted(path.name for path in evidence.glob("*.png"))
    assert all(name in frames for name in (
        "saved-groups-info.png", "saved-group-hidden_author.png", "saved-group-live-range.png",
    ))
    (evidence / "native-verification.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "theme": args.theme, "platform": args.platform, "storage": args.storage,
        "groups": len(manifest["groups"]), "notes_messages": len(notes["message_ids"]),
        "live_note_message_id": json.loads((evidence / "saved-live-refresh-receipt.json").read_text())["message_id"],
        "live_refresh_range_and_viewport": True,
        "frames": frames, "return_code": result.returncode,
        "boundary": "Actual Qt window and real Python TCP service; independently retained message IDs. Read/navigation only, remaining Saved actions are not accepted here.",
    }, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--storage", choices=("json", "sqlite"), default="sqlite")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    assert not evidence.exists(), "Use fresh evidence; existing verification is preserved"
    option = "state_file" if args.storage == "json" else "db_file"
    filename = "state.json" if args.storage == "json" else "state.sqlite3"
    original = scenario.sdk_run

    def native_run(binary: Path, endpoint: tuple, manifest: Path, mode: str,
                   count: int, directory: Path) -> None:
        assert binary == args.binary and mode == "normal" and count == 1
        verify_desktop(args, endpoint, manifest, directory)

    scenario.sdk_run = native_run
    try:
        scenario.verify({option: str(evidence / filename)}, args.binary, evidence)
    finally:
        scenario.sdk_run = original
    print("Actual native Saved groups and durable service workflow passed", args.storage, args.theme)


if __name__ == "__main__":
    main()
