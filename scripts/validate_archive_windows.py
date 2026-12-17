"""Exercise real archive windows against an owned TCP/SQLite service."""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import threading
import time
from collections import Counter
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts.validate_connection_resume import Peer, send
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType
from server.server.state import ConversationRecord, InMemoryState


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    parser.add_argument("--qt-bin", required=True, type=Path)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    args = parser.parse_args()
    if not args.binary.is_file() or not (args.qt_bin / "Qt6Core.dll").is_file():
        parser.error("A built desktop executable and Qt bin directory are required")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    database = evidence / "service.sqlite3"
    app = ServerApplication(db_file=str(database))
    # These are input records; the desktop still uses production search/history APIs.
    tokens = "archive-ui-token archive-ui-retry archive-ui-slow archive-ui-unconfirmed"
    for identifier, archived in (("archive_ui_outside", False), ("archive_ui_peer", True)):
        app.state.conversations[identifier] = ConversationRecord(
            conversation_id=identifier,
            participant_user_ids=["u_alice", "u_bob"],
            title="Archived search" if archived else "Outside archive",
            peer_kind="group",
            roles={"u_alice": "owner", "u_bob": "member"},
            messages=[{
                "message_id": f"archive_ui_{index:03}" if archived else f"outside_{index:03}",
                "sender_user_id": "u_bob",
                "text": (tokens if index < 25 else "Older conversation history") + f" {index:03}",
                "created_at_ms": 1700000000000 + index * 1000,
            } for index in range(90)],
        )
        if archived:
            app.state.archived_conversations.setdefault("u_alice", set()).add(identifier)
    dispatch = app.dispatch
    search_events: list[str] = []
    retry_failed = threading.Event()
    delayed = threading.Event()

    def delayed_dispatch(message, *, business_replies=None):
        response = dispatch(message, business_replies=business_replies)
        if message.get("payload", {}).get("text") == "archive-window-pending-close":
            delayed.set()
            time.sleep(0.35)
        payload = message.get("payload", {})
        if payload.get("archived_only") is True:
            query = payload.get("query", "")
            search_events.append(query)
            if query == "archive-ui-slow":
                time.sleep(0.4)
            elif query == "archive-ui-retry" and not retry_failed.is_set():
                retry_failed.set()
                # Negative fixture: preserve the actual envelope and surface a failed RPC.
                response = dict(response)
                response["type"] = "error"
                response["payload"] = {"code": "TEMPORARY_UNAVAILABLE", "message": "Retry archive search"}
            elif query == "archive-ui-unconfirmed":
                response["payload"].pop("archived_only", None)
        return response

    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    serving = threading.Thread(target=server.serve_forever, daemon=True)
    stop = threading.Event()
    failures: list[Exception] = []
    received = threading.Event()
    renamed = threading.Event()

    def remote_sender() -> None:
        try:
            with Peer(server.server_address) as bob:
                bob.login("bob")
                deadline = time.monotonic() + 35
                while not (evidence / "archive-remote-ready").exists():
                    if stop.wait(0.02):
                        return
                    if time.monotonic() >= deadline:
                        raise TimeoutError("The archive never reached the real remote-push checkpoint")
                send(bob, "archive-window-remote-push")
                received.set()
                deadline = time.monotonic() + 35
                while not (evidence / "archive-name-rename-ready").exists():
                    if stop.wait(0.02):
                        return
                    if time.monotonic() >= deadline:
                        raise TimeoutError("The native views did not reach the real name checkpoint")
                response = bob.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Renamed Bob"})
                assert response["type"] == "profile_response"
                renamed.set()
        except Exception as error:  # noqa: BLE001 - propagate worker errors to the owning test
            failures.append(error)

    env = os.environ.copy()
    env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(args.qt_bin.resolve().parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = env["QT_PLUGIN_PATH"] + "/platforms"
    env.setdefault("QT_QPA_PLATFORM", "windows")
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    command = [str(args.binary.resolve()), "--ui-archive-windows-smoke", "--host", "127.0.0.1",
               "--port", str(server.server_address[1]), "--user", "alice", "--password", "alice_pw",
               "--device", "archive-window-validation", "--cache-file", str(evidence / "account.cache"),
               "--smoke-save-dir", str(evidence)]
    sender = threading.Thread(target=remote_sender, daemon=True)
    try:
        with patch.object(app, "dispatch", delayed_dispatch):
            serving.start()
            sender.start()
            with (evidence / "desktop.log").open("w", encoding="utf-8") as output:
                result = subprocess.run(command, cwd=REPO, env=env, stdout=output,
                                        stderr=subprocess.STDOUT, timeout=75, check=False)
            stop.set()
            sender.join(timeout=5)
            assert not sender.is_alive() and not failures, failures
            desktop_log = (evidence / "desktop.log").read_text(encoding="utf-8")
            failure_summary = "\n".join(line for line in desktop_log.splitlines() if "workflow failed:" in line)
            assert result.returncode == 0, failure_summary + "\n" + desktop_log[-7000:]
            assert delayed.is_set() and received.is_set(), "The delayed real ACK and remote sender were not exercised"
            assert renamed.is_set(), "The real remote public profile was not renamed"
    finally:
        stop.set()
        if serving.is_alive():
            server.shutdown()
        server.server_close()
        if serving.is_alive():
            serving.join(timeout=5)
        if sender.is_alive():
            sender.join(timeout=5)
    log = (evidence / "desktop.log").read_text(encoding="utf-8")
    match = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", log)
    assert match and match.group(1) == match.group(2) == args.expected_qt_version
    assert "[ok] real archive windows:" in log
    assert "[ok] real archive search UI:" in log
    assert "[ok] real multiwindow passcode:" in log
    assert "[ok] real shared user names:" in log
    pagination = [json.loads(line.removeprefix("[archive-pagination] "))
                  for line in log.splitlines() if line.startswith("[archive-pagination] ")]
    assert [item["phase"] for item in pagination] == [
        "first-data", "first-ready", "scrolled", "second-ready",
    ], pagination
    first_data, first_ready, scrolled, second_ready = pagination
    for item in pagination[1:]:
        assert item["visible"] and item["viewport_height"] > 0, item
        assert item["minimum"] <= item["value"] <= item["maximum"], item
    assert [item["elapsed_ms"] for item in pagination] == sorted(
        item["elapsed_ms"] for item in pagination
    ), pagination
    for item in (first_data, first_ready, scrolled):
        assert item["rows"] == item["results"] == 20 and item["has_more"], item
    assert not first_ready["loading"] and first_ready["maximum"] > first_ready["minimum"], first_ready
    assert first_ready["value"] == first_ready["minimum"], first_ready
    assert scrolled["value"] == scrolled["maximum"] == first_ready["maximum"], scrolled
    assert scrolled["value"] > first_ready["value"], pagination
    assert second_ready["rows"] == second_ready["results"] == 25, second_ready
    assert not second_ready["loading"] and not second_ready["has_more"], second_ready
    assert second_ready["value"] == scrolled["value"], pagination
    assert search_events.count("archive-ui-retry") == 2
    assert "archive-ui-unconfirmed" in search_events and "archive-ui-slow" in search_events
    restored = InMemoryState(db_file=str(database), seed_defaults=False)
    expected = ("archive-window-pending-close", "archive-window-remote-push", "archive-window-primary-continues")
    counts = Counter(row["text"] for row in restored.conversations["conv_alice_bob"].messages)
    assert all(counts[text] == 1 for text in expected), {text: counts[text] for text in expected}
    for name in ("real-archive-window.png", "real-archive-primary.png",
                 "archive-search-cold-light.png", "archive-search-cold-dark.png",
                 "archive-search-empty.png", "archive-search-error.png", "archive-header-restored.png",
                 "real-root-passcode-lock.png", "real-archive-passcode-lock.png",
                 "real-archive-passcode-restored.png"):
        assert (evidence / name).stat().st_size > 1000
    for owner in ("primary", "archive"):
        for phase in ("initial", "renamed", "alias", "restored"):
            assert (evidence / f"real-user-names-{owner}-{phase}.png").stat().st_size > 1000
    (evidence / "result.json").write_text(json.dumps({
        "return_code": result.returncode,
        "qt_version": match.group(1),
        "persisted_messages": {text: counts[text] for text in expected},
        "delayed_ack": delayed.is_set(),
        "remote_push": received.is_set(),
        "public_name_rename": renamed.is_set(),
        "archive_queries": search_events,
        "archive_pagination": pagination,
        "boundary": "Active-account archive/search/local-window-lock increment; inactive-account runtime and full native geometry remain open",
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok] Native archive window lifecycle, real shared-provider messaging and independent SQLite reload")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
