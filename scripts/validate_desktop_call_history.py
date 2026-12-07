"""Real desktop Calls controls over an owned durable history fixture."""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.call_history_transport_fixture import drop_first_call_history_reply
from scripts.validate_connection_resume import local_server
from scripts.validate_contact_batch import Peer, seed_users
from scripts.validate_contact_selection_sdk import seed_contacts
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType
from server.server.state import CallHistoryRecord


def verify_desktop(binary: Path, evidence: Path, qt_bin: Path | None, *,
                   picker: bool = False, theme: str = "light", **storage) -> None:
    app = ServerApplication(**storage)
    evidence.mkdir(parents=True, exist_ok=True)
    ids = seed_users(app) if picker else {}
    presence_queries = []
    base = 1_700_000_000_000
    grouped = []
    # UI fixture records exercise one row across a page boundary and older rows
    # that require scrolling. The lifecycle itself is covered by call validators.
    for index in range(130):
        outgoing = index < 110 or index % 2 == 0
        identifier = f"history_fixture_{index:04d}"
        started = base if index < 110 else base - 86_400_000
        app.state.call_history[identifier] = CallHistoryRecord(
            call_id=identifier,
            caller_user_id="u_alice" if outgoing else "u_bob",
            callee_user_id="u_bob" if outgoing else "u_alice",
            kind="video" if index % 2 else "audio", outcome="ended",
            started_at_ms=started, accepted_at_ms=started,
            ended_at_ms=base + (130 - index) * 1000,
        )
        if index < 110:
            grouped.append(identifier)
    app.state.save_runtime_state()
    pages = []
    attempts = []
    list_history = app.call_session_service.list_history
    delete_batch = app.call_session_service.delete_history_batch

    def observed_history(user_id, before, limit):
        pages.append((before, limit))
        return list_history(user_id, before, limit)

    request_ids = []

    def interrupted_delete(user_id, call_ids, for_everyone, *, request_id=""):
        assert user_id == "u_alice" and call_ids == grouped and not for_everyone
        attempts.append(list(call_ids))
        request_ids.append(request_id)
        if len(attempts) == 1:
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned grouped deletion failure")):
                return delete_batch(user_id, call_ids, for_everyone, request_id=request_id)
        if len(attempts) == 3:
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("receipt replay must not write")):
                return delete_batch(user_id, call_ids, for_everyone, request_id=request_id)
        return delete_batch(user_id, call_ids, for_everyone, request_id=request_id)

    app.call_session_service.list_history = observed_history
    app.call_session_service.delete_history_batch = interrupted_delete
    dispatch = app.dispatch

    def observed_dispatch(message, **options):
        response = dispatch(message, **options)
        if message.get("type") == MessageType.PRESENCE_QUERY_REQUEST and response["type"] == "presence_query_response":
            presence_queries.append(deepcopy(response["payload"]))
        if message.get("type") == "call_history_delete_request":
            body = response.get("payload", {})
            print("[call-history-response]", response.get("type"), body.get("code", ""),
                  "removed", len(body.get("removed_call_ids", [])), flush=True)
        return response

    app.dispatch = observed_dispatch
    env = os.environ.copy()
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    if qt_bin:
        env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    evidence.mkdir(parents=True, exist_ok=True)
    initialize = ThreadedControlPlaneServer.__init__
    drops = []

    def owned_server(server, *args, **options):
        initialize(server, *args, **options)
        drops.append(drop_first_call_history_reply(server))

    with patch.object(ThreadedControlPlaneServer, "__init__", owned_server), local_server(app) as address:
        if picker:
            seed_contacts(app, address, ids)
            with Peer(address) as owner:
                owner.login("alice")
                for name, alias in (("bob", "Zulu Bob"), ("carol", "Alpha Carol")):
                    assert owner.request(MessageType.CONTACT_EDIT, {
                        "target_user_id": ids[name], "display_name": alias,
                    })["type"] == "contact_list_response"
            with Peer(address) as bob:
                bob.login("bob")
            app.presence_service.privacy.update(ids["dana"], {"audience": "nobody", "revision": 0})
            with app.state.persistence_guard():
                for session in app.state.sessions.values():
                    for name, seconds in (("bob", 120), ("carol", 7200), ("dana", 4 * 86400)):
                        if session.user_id == ids[name]:
                            session.last_seen_at = time.time() - seconds
                app.state.save_runtime_state()
            (evidence / "call-picker-input.json").write_text(json.dumps(ids), encoding="utf-8")
        preferences = evidence / "Telegram-like"
        preferences.mkdir(exist_ok=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8",
        )
        result = subprocess.run([
            str(binary.resolve()), "--ui-call-history-smoke", "--host", address[0],
            "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
            "--device", "call-history-ui-fixture", "--cache-file", "",
            "--conversation", "conv_alice_bob",
            "--smoke-save-dir", str(evidence.resolve()),
        ], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            encoding="utf-8", errors="replace", timeout=60, check=False)
        (evidence / "desktop.log").write_text(result.stdout, encoding="utf-8")
        if result.returncode:
            print("[call-history-fixture] attempt sizes", [len(ids) for ids in attempts],
                  "page limits", [limit for _, limit in pages],
                  "remaining", len(list_history("u_alice", "", 100).entries), flush=True)
            print(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", result.stdout))
        assert result.returncode == 0, "The actual Calls workflow failed"
        assert [limit for _, limit in pages[:3]] == [100, 20, 20], "Calls requested different source page sizes"
        assert len(attempts) == 3, "Save failure/lost-reply recovery changed the deletion request count"
        assert drops and drops[0].is_set(), "The owned committed deletion reply was not dropped"
        assert request_ids[0] and len(set(request_ids)) == 1, "An uncertain deletion changed its request identifier"
        if picker:
            projected = [item for response in presence_queries for item in response["users"]]
            assert any(item["user_id"] == ids["carol"] and not item["online"]
                       and item["last_seen_at_ms"] > 0 for item in projected)
            assert any(item["user_id"] == ids["dana"] and item["approximate"] == "week"
                       and not item["online"] and item["last_seen_at_ms"] == 0 for item in projected)
        assert len(list_history("u_alice", "", 100).entries) == 21
        assert len(list_history("u_bob", "", 100).entries) == 100
        redial, = app.state.calls.values()
        assert redial.kind == "audio" and redial.state == "canceled"
        assert app.state.call_history[redial.call_id].kind == "audio"
    restored = ServerApplication(**storage)
    assert len(restored.call_session_service.list_history("u_alice", "", 100).entries) == 21
    bob = restored.call_session_service.list_history("u_bob", "", 100)
    assert len(bob.entries) == 100 and bob.next_before
    assert len(restored.call_session_service.list_history("u_bob", bob.next_before, 100).entries) == 31
    print("[ok] actual Calls grouping/paging, cancel, account guard, failed save/lost-reply recovery and durable private deletion")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--picker", action="store_true")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("--binary must be a built desktop executable")
    with tempfile.TemporaryDirectory(prefix="desktop-call-history-") as directory:
        verify_desktop(args.binary, args.evidence_dir or Path(directory) / "renders", args.qt_bin,
                       db_file=str(Path(directory) / "service.sqlite3"), picker=args.picker, theme=args.theme)
