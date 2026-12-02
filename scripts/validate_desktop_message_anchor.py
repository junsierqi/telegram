"""Actual viewer Show in Chat with evicted history and owned late replies."""
from __future__ import annotations

import argparse
from base64 import b64encode
from collections import Counter
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, ErrorResponsePayload, MessageType, ServiceError, make_response
from server.server.state import AttachmentRecord, ConversationRecord


CONVERSATION = "conv_alice_bob"
TARGET = "anchor_message_0000"


def owned_png() -> bytes:
    def chunk(kind: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff))

    pixels = (b"\0" + b"\x33\x90\xec\xff" * 8) * 8
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


def verify_desktop(binary: Path, evidence: Path, qt_bin: Path | None, **storage) -> None:
    evidence.mkdir(parents=True, exist_ok=True)
    for marker in ("anchor-route-changed", "anchor-account-changed", "anchor-remove-target"):
        path = evidence / marker
        if path.is_file():
            path.unlink()
    app = ServerApplication(**storage)
    messages = [{
        "message_id": f"anchor_message_{index:04d}", "sender_user_id": "u_alice",
        "text": "Owned anchor image" if index == 0 else f"Owned history message {index}",
        "created_at_ms": 1_700_000_000_000 + index * 1000,
    } for index in range(120)]
    png = owned_png()
    app.state.attachments["anchor_image"] = AttachmentRecord(
        "anchor_image", CONVERSATION, "u_alice", "anchor.png", "image/png", len(png),
        content_b64=b64encode(png).decode("ascii"),
    )
    messages[0]["attachment_id"] = "anchor_image"
    app.state.conversations[CONVERSATION] = ConversationRecord(
        CONVERSATION, ["u_alice", "u_bob"], messages, peer_kind="user",
    )
    app.state.conversations["anchor_other"] = ConversationRecord(
        "anchor_other", ["u_alice"], [], peer_kind="user",
    )
    app.state.save_runtime_state()
    dispatch = app.dispatch
    phase = 0
    pages = Counter()
    released = set()
    removed = False

    def observed_dispatch(message, **options):
        nonlocal phase, removed
        body = message.get("payload", {})
        if (message.get("type") != "conversation_sync"
                or body.get("history_limits", {}).get(CONVERSATION) != 25):
            return dispatch(message, **options)
        assert body.get("conversation_ids") == [CONVERSATION]
        before = body.get("before_message_ids", {}).get(CONVERSATION, "")
        if not before:
            phase += 1
            return dispatch(message, **options)
        pages[phase] += 1
        if phase == 2 and pages[phase] == 1:
            return make_response(
                MessageType.ERROR, correlation_id=message["correlation_id"],
                session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                payload=ErrorResponsePayload(ErrorCode.UNKNOWN, "Owned history read failure."),
            ).to_dict()
        if phase in (4, 5):
            marker = "anchor-account-changed" if phase == 5 else "anchor-route-changed"
            deadline = time.monotonic() + 5
            while not (evidence / marker).is_file() and time.monotonic() < deadline:
                time.sleep(.005)
            assert (evidence / marker).is_file(), "The owned stale-reply barrier was not released"
            released.add(phase)
        if phase == 6 and not removed:
            assert (evidence / "anchor-remove-target").is_file()
            app.chat_service.delete_message(
                conversation_id=CONVERSATION, actor_user_id="u_alice", message_id=TARGET,
            )
            removed = True
        return dispatch(message, **options)

    app.dispatch = observed_dispatch
    env = os.environ.copy()
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    if qt_bin:
        env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    with local_server(app) as address:
        result = subprocess.run([
            str(binary.resolve()), "--ui-message-anchor-smoke", "--host", address[0],
            "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
            "--device", "message-anchor-fixture", "--conversation", CONVERSATION,
            "--cache-file", "", "--smoke-save-dir", str(evidence.resolve()),
        ], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=90)
        if result.returncode:
            print("[anchor-fixture] exit", hex(result.returncode & 0xffffffff),
                  "phase", phase, "page counts", dict(pages))
            print(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", result.stdout))
        assert result.returncode == 0, "Actual viewer message-anchor navigation failed"
        assert phase == 6 and released == {4, 5} and removed
        assert pages == {1: 4, 2: 1, 3: 4, 4: 1, 5: 1, 6: 4}, "Anchor requests skipped or repeated pages"
    restored = ServerApplication(**storage)
    deleted, = [item for item in restored.state.conversations[CONVERSATION].messages
                if item["message_id"] == TARGET]
    assert deleted["deleted"]
    try:
        restored.chat_service.fetch_attachment(attachment_id="anchor_image", requester_user_id="u_alice")
    except ServiceError as error:
        assert error.code in (ErrorCode.UNKNOWN_ATTACHMENT, ErrorCode.ATTACHMENT_ACCESS_DENIED)
    else:
        raise AssertionError("The deleted anchor attachment remained retrievable")
    print("[ok] actual viewer menu loaded/highlighted an evicted anchor, reported failure/deletion and rejected stale replies")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="desktop-message-anchor-") as directory:
        verify_desktop(args.binary, args.evidence_dir or Path(directory) / "evidence", args.qt_bin,
                       db_file=str(Path(directory) / "service.sqlite3"))
