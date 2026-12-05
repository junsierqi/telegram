"""Verify actual Main/retained archive transfer controls with an owned real service."""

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
from collections import Counter
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.services.attachment_store import AttachmentBlobStore
from server.server.state import ConversationRecord, InMemoryState

BLOCK = 65536
CASES = {
    "cross-cancel": [0, BLOCK],
    "closed-view": [0, BLOCK, 2 * BLOCK],
    "second-file": [0, BLOCK, 2 * BLOCK],
    "selected-cancel": [0, BLOCK],
    "selected-success": [0, BLOCK, 2 * BLOCK],
    "last-progress": [0, BLOCK, 2 * BLOCK],
    "retired-view": [0, BLOCK],
}
CAPTURES = (
    "real-download-primary-pending",
    "real-download-archive-pending",
    "real-download-primary-completed",
    "real-download-archive-completed",
    "real-download-primary-history",
    "real-download-archive-history",
    "real-download-before-final-cancel",
    "real-document-archive-progress",
    "real-document-archive-cancelled",
    "real-document-archive-completed",
)


def atomic_json(path: Path, value: object) -> None:
    pending = path.with_suffix(".pending")
    pending.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")
    os.replace(pending, path)


def payload(seed: int) -> bytes:
    return bytes((index * 37 + seed) % 256 for index in range(2 * BLOCK + 19))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    parser.add_argument("--qt-bin", required=True, type=Path)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    if not args.binary.is_file() or not (args.qt_bin / "Qt6Core.dll").is_file():
        parser.error("A built native desktop and Qt runtime directory are required")
    root = args.evidence_dir.resolve()
    root.mkdir(parents=True, exist_ok=False)
    database, blobs = root / "service.sqlite3", root / "blobs"
    app = ServerApplication(db_file=str(database), attachment_dir=str(blobs))
    app.state.conversations["download_ui_peer"] = ConversationRecord(
        conversation_id="download_ui_peer",
        participant_user_ids=["u_alice", "u_bob"],
        title="Download integration",
        peer_kind="group",
        roles={"u_alice": "owner", "u_bob": "member"},
        messages=[],
    )
    app.state.archived_conversations.setdefault("u_alice", set()).add(
        "download_ui_peer"
    )
    app.state.save_runtime_state()
    dispatch = app.dispatch
    events: list[dict] = []
    stopped = threading.Event()
    lock = threading.Lock()

    def observed(message: dict, *, business_replies=None) -> dict:
        response = dispatch(message, business_replies=business_replies)
        request = message.get("payload", {})
        kind = message.get("type", "")
        case = ""
        if kind == "attachment_fetch_chunk_request":
            arm_path = root / "transfer-gate.json"
            armed = (
                json.loads(arm_path.read_text(encoding="utf-8"))
                if arm_path.exists()
                else {}
            )
            if armed.get("attachment_id") == request.get("attachment_id"):
                case = armed.get("case", "")
                marker = root / f"transfer-entered-{case}.json"
                if (
                    request.get("offset_bytes") == armed.get("offset_bytes")
                    and not marker.exists()
                ):
                    # Timing-only fixture: the production handler already authenticated,
                    # authorized and read this bounded response. Keep its payload intact.
                    atomic_json(
                        marker,
                        {
                            "case": case,
                            "offset": request.get("offset_bytes"),
                            "response_type": response.get("type"),
                        },
                    )
                    deadline = time.monotonic() + 15
                    while not (root / f"transfer-release-{case}").exists():
                        if (
                            stopped.wait(0.005)
                            or (root / "transfer-release-all").exists()
                        ):
                            break
                        if time.monotonic() >= deadline:
                            raise TimeoutError(
                                "The owned UI never released its real bounded response"
                            )
        with lock:
            events.append(
                {
                    "type": kind,
                    "case": case,
                    "attachment_id": request.get("attachment_id", ""),
                    "offset": request.get("offset_bytes"),
                    "limit": request.get("limit_bytes"),
                    "response_type": response.get("type", ""),
                    "error_code": response.get("payload", {}).get("code", ""),
                }
            )
        return response

    app.dispatch = observed
    preferences = root / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name="
        + ("Tinted" if args.theme == "dark" else "Classic")
        + "\n",
        encoding="utf-8",
    )
    env = os.environ.copy()
    env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(args.qt_bin.resolve().parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = env["QT_PLUGIN_PATH"] + "/platforms"
    env["QT_QPA_PLATFORM"] = "windows"
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    binary_hash = hashlib.sha256(args.binary.read_bytes()).hexdigest()
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        serving = threading.Thread(target=server.serve_forever, daemon=True)
        serving.start()
        command = [
            str(args.binary.resolve()),
            "--ui-download-transfer-smoke",
            "--host",
            "127.0.0.1",
            "--port",
            str(server.server_address[1]),
            "--user",
            "alice",
            "--password",
            "alice_pw",
            "--device",
            "real-transfer-validation",
            "--cache-file",
            str(root / "account.cache"),
            "--smoke-save-dir",
            str(root),
        ]
        try:
            result = subprocess.run(
                command,
                cwd=REPO,
                env=env,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=120,
                check=False,
            )
            (root / "interaction.log").write_text(
                result.stdout + result.stderr, encoding="utf-8"
            )
        finally:
            stopped.set()
            server.shutdown()
            serving.join(timeout=5)
            atomic_json(root / "server-events.json", events)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "desktop real download transfer workflow smoke ok" in result.stdout
    versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", result.stdout)
    assert (
        versions and versions.group(1) == versions.group(2) == args.expected_qt_version
    )
    assert "[qt-platform] windows" in result.stdout
    assert hashlib.sha256(args.binary.read_bytes()).hexdigest() == binary_hash
    observed_result = json.loads((root / "real-download-result.json").read_text())
    assert observed_result["saved_callbacks"] == observed_result["index_records"] == 3
    assert observed_result["final_progress_cancelled"] is True
    assert observed_result["bubble_progress_cancel_scope"] is True
    identifiers = {observed_result["attachment_a"], observed_result["attachment_b"]}
    ranges = [
        event
        for event in events
        if event["type"] == "attachment_fetch_chunk_request"
        and event["attachment_id"] in identifiers
    ]
    assert len(ranges) == 18, ranges
    assert not any(
        event["type"] == "attachment_fetch_request"
        and event["attachment_id"] in identifiers
        for event in events
    ), "Actual Main ordinary download fell back to a whole fetch"
    for case, offsets in CASES.items():
        matched = [event for event in ranges if event["case"] == case]
        assert [event["offset"] for event in matched] == offsets, (case, matched)
        assert all(
            event["limit"] == BLOCK
            and event["response_type"] == "attachment_fetch_chunk_response"
            for event in matched
        ), matched
    assert Counter(event["type"] for event in events)["login_request"] == 1, (
        "Archive created another login"
    )
    expected_files = {
        "shared-stream.bin": b"existing ordinary sentinel",
        "shared-stream (2).bin": payload(11),
        "shared-stream (3).bin": payload(67),
        "selected.bin": payload(11),
        "last-selected.bin": b"last sentinel",
    }
    output = root / "files"
    assert {path.name for path in output.iterdir()} == set(expected_files)
    for name, expected in expected_files.items():
        assert (output / name).read_bytes() == expected, name
    index = json.loads((root / "local-download-index.json").read_text())
    assert index["version"] == 2 and len(index["files"]) == 3
    assert {Path(record["path"]).name for record in index["files"]} == {
        "shared-stream (2).bin",
        "shared-stream (3).bin",
        "selected.bin",
    }
    assert {record["attachment"] for record in index["files"]} == identifiers
    restored = InMemoryState(db_file=str(database), seed_defaults=False)
    store = AttachmentBlobStore(blobs)
    for identifier, seed in (
        (observed_result["attachment_a"], 11),
        (observed_result["attachment_b"], 67),
    ):
        record = restored.attachments[identifier]
        assert (
            record.storage_key
            and not record.content_b64
            and record.size_bytes == 2 * BLOCK + 19
        )
        assert store.get(record.storage_key) == payload(seed)
    captures = {}
    for name in CAPTURES:
        path = root / (name + ".png")
        content = path.read_bytes()
        assert content[:8] == b"\x89PNG\r\n\x1a\n" and len(content) > 1000
        captures[path.name] = hashlib.sha256(content).hexdigest()
    atomic_json(
        root / "verification.json",
        {
            "return_code": 0,
            "binary_sha256": binary_hash,
            "qt_version": args.expected_qt_version,
            "qt_platform": "windows",
            "theme": args.theme,
            "range_requests": ranges,
            "saved_callbacks": 3,
            "durable_index_rows": 3,
            "independent_sqlite_blob_reload": True,
            "captures": captures,
            "validation_type": "real-product-path",
            "fixture_boundary": "Owned input group; timing-only hold of intact production response and explicit epoch/final-progress controller timing. No fabricated successful bytes or weakened authority.",
            "acceptance_boundary": "One primary/retained archive ordinary transfer with actual bubble start/progress/icon Cancel/loaded transition and scoped role fixtures. Library/legacy transport, inactive accounts/global/mobile/Wallet remain open. No global pixel/DPI/performance acceptance.",
        },
    )
    print(
        "[ok] actual Main root/archive real TCP bounded transfers/cancel/files/index and independent durable data"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
