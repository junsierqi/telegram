"""Owned history pages must not reset another conversation's pagination."""
from __future__ import annotations

import argparse
import copy
from dataclasses import asdict
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import (
    ConversationSyncRequestPayload, ErrorCode, MessageType, ServiceError, conversation_scope_ids,
)
from server.server.state import ConversationRecord


TARGET = "conv_alice_bob"
OTHER = "history_scope_other"
FOREIGN = "history_scope_foreign"


def fixture(**storage) -> ServerApplication:
    app = ServerApplication(**storage)
    for identifier, participants, count in (
        (TARGET, ["u_alice", "u_bob"], 120),
        (OTHER, ["u_alice"], 90),
        (FOREIGN, ["u_bob"], 10),
    ):
        app.state.conversations[identifier] = ConversationRecord(
            conversation_id=identifier, participant_user_ids=participants,
            messages=[{
                "message_id": f"{identifier}_{index:04d}",
                "sender_user_id": participants[0], "text": f"History fixture {index}",
                "created_at_ms": 1_700_000_000_000 + index,
            } for index in range(count)], peer_kind="user",
        )
    app.state.save_runtime_state()
    return app


def verify_scope(**storage) -> None:
    try:
        conversation_scope_ids(["\ud800"])
    except ServiceError as error:
        assert error.code == ErrorCode.INVALID_INPUT_PAYLOAD
    else:
        raise AssertionError("A non-UTF-8 conversation scope was accepted")
    app = fixture(**storage)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")

        def page(identifiers, **options):
            return alice.request(MessageType.CONVERSATION_SYNC, {
                "conversation_ids": identifiers, "history_limits": {TARGET: 25, OTHER: 15},
                **options,
            })

        reply = page([TARGET])
        assert reply["type"] == "conversation_sync"
        rows = reply["payload"]["conversations"]
        assert [row["conversation_id"] for row in rows] == [TARGET], (
            "A scoped history page returned unrelated conversations"
        )
        first, = rows
        assert len(first["messages"]) == 25 and first["has_more"]
        following = page([TARGET], before_message_ids={TARGET: first["next_before_message_id"]})
        second, = following["payload"]["conversations"]
        assert len(second["messages"]) == 25 and second["has_more"]
        assert not ({item["message_id"] for item in first["messages"]}
                    & {item["message_id"] for item in second["messages"]})
        other, = page([OTHER])["payload"]["conversations"]
        assert len(other["messages"]) == 15 and other["has_more"]
        scoped = page([TARGET], cursors={FOREIGN: "old", "missing-history-room": "old"})
        assert scoped["payload"]["removed_conversation_ids"] == []
        empty = page([])["payload"]
        assert empty["conversations"] == [] and empty["sync_mode"] == "delta"
        for invalid in ({}, TARGET, [True], [TARGET, TARGET], [""], ["x" * 257],
                        ["\u00e9" * 129], [str(index) for index in range(1001)]):
            assert page(invalid)["type"] == "error", "An invalid history scope was accepted"
        for inaccessible in ([FOREIGN], [TARGET, FOREIGN], ["missing-history-room"]):
            assert page(inaccessible)["type"] == "error", "An inaccessible history scope was accepted"
        legacy = alice.request(MessageType.CONVERSATION_SYNC, {})["payload"]
        assert {TARGET, OTHER} <= {row["conversation_id"] for row in legacy["conversations"]}
        assert legacy["sync_mode"] == "snapshot"
        typed_defaults = alice.request(
            MessageType.CONVERSATION_SYNC, asdict(ConversationSyncRequestPayload()),
        )["payload"]
        assert typed_defaults["sync_mode"] == "snapshot"
        assert {TARGET, OTHER} <= {row["conversation_id"] for row in typed_defaults["conversations"]}
    print("[ok] scoped history, independent cursors, empty/invalid/private scopes and legacy full sync")


def verify_typed(binary: Path, **storage) -> None:
    app = fixture(**storage)
    dispatch = app.dispatch
    observations = []

    def observed_dispatch(message, **options):
        body = message.get("payload", {})
        if message.get("type") != "conversation_sync" or not body.get("history_limits"):
            return dispatch(message, **options)
        scope = body.get("conversation_ids")
        assert isinstance(scope, list) and len(scope) == 1
        observations.append(scope[0])
        marker = body.get("before_message_ids", {}).get(TARGET, "")
        if marker not in ("legacy-broad", "duplicate-scope", "missing-scope", "malformed-scope"):
            return dispatch(message, **options)
        request = copy.deepcopy(message)
        request["payload"].pop("conversation_ids", None)
        request["payload"].pop("before_message_ids", None)
        response = dispatch(request, **options)
        rows = response["payload"]["conversations"]
        if marker == "duplicate-scope":
            rows.append(copy.deepcopy(next(row for row in rows if row["conversation_id"] == TARGET)))
        elif marker == "missing-scope":
            response["payload"]["conversations"] = [row for row in rows if row["conversation_id"] != TARGET]
        elif marker == "malformed-scope":
            response["payload"]["conversations"] = {}
        return response

    app.dispatch = observed_dispatch
    with local_server(app) as address:
        result = subprocess.run(
            [str(binary.resolve()), "--history-page-scope", str(address[1])],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30,
        )
        if result.returncode:
            print(result.stdout)
        assert result.returncode == 0, "The actual shared provider history scope failed"
        assert observations == [TARGET, OTHER, TARGET, TARGET, TARGET, TARGET, TARGET]
    print("[ok] actual shared C++ history pages preserved another conversation's cursor")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="history-page-scope-") as directory:
        root = Path(directory)
        verify_scope(db_file=str(root / "history.sqlite3"))
        verify_scope(state_file=str(root / "history.json"))
        if args.binary:
            verify_typed(args.binary, db_file=str(root / "typed.sqlite3"))
