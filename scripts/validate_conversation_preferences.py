"""Verify private ordered conversation preferences over real TCP and local storage."""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_conversation_unread_state import login
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CONVERSATION_ID = "conv_alice_bob"
OPERATIONS = {
    "pinned": MessageType.CONVERSATION_PIN_TOGGLE_REQUEST,
    "archived": MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST,
    "muted_until_ms": MessageType.CONVERSATION_MUTE_UPDATE_REQUEST,
}


def state(value: dict, actor: str) -> dict:
    result = value.get("preferences_state")
    assert isinstance(result, dict), "Canonical preference state is missing"
    assert result["user_id"] == actor and result["conversation_id"] == CONVERSATION_ID
    assert type(result["pinned"]) is bool and type(result["archived"]) is bool
    assert type(result["muted_until_ms"]) is int
    assert type(result["version"]) is int and 0 <= result["version"] <= 2147483647
    return result


def snapshot(peer: Peer) -> dict:
    rows = peer.request(MessageType.CONVERSATION_SYNC, {})["payload"]["conversations"]
    return next(row for row in rows if row["conversation_id"] == CONVERSATION_ID)


def update(peer: Peer, flag: str, value: bool | int) -> dict:
    return peer.request(OPERATIONS[flag], {"conversation_id": CONVERSATION_ID, flag: value})


def preference_events(peer: Peer) -> list[dict]:
    peer.request(MessageType.SESSION_INFO_REQUEST, {})
    result = [item for item in peer.pending if item["type"] == "conversation_preferences_changed"]
    peer.pending.clear()
    return result


def check_preferences(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as primary, Peer(endpoint) as secondary, Peer(endpoint) as bob:
        login(primary, "alice", "preferences-primary")
        login(secondary, "alice", "preferences-secondary")
        login(bob, "bob", "preferences-other")
        assert primary.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION_ID, "text": "Owned preference cursor baseline",
        })["type"] == "message_deliver"
        baseline = snapshot(secondary)
        current = state(baseline, secondary.actor)
        assert current["version"] == 0
        general_version = baseline["version"]
        cursor = baseline["messages"][-1]["message_id"]
        secondary.pending.clear()
        bob.pending.clear()
        for flag, value in (("pinned", True), ("archived", True), ("muted_until_ms", -1),
                            ("pinned", False), ("archived", False), ("muted_until_ms", 0)):
            previous = current
            reply = update(primary, flag, value)
            assert reply["type"] != "error", reply
            current = state(reply, primary.actor)
            assert current == {**previous, flag: value, "version": previous["version"] + 1}
            events = preference_events(secondary)
            assert len(events) == 1 and state(events[0], secondary.actor) == current
            assert not preference_events(bob), "Another participant received private preference state"
            assert state(snapshot(secondary), secondary.actor) == current
            assert snapshot(secondary)["version"] == general_version, "Preference advanced message cursor"

        secondary.pending.clear()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned failed preferences")):
            failed = update(primary, "pinned", True)
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert state(snapshot(primary), primary.actor) == current
        assert not preference_events(secondary), "Failed update emitted a successful preference event"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("no-op must not save")) as save:
            assert state(update(primary, "pinned", False), primary.actor) == current
            save.assert_not_called()
        assert not preference_events(secondary), "No-op emitted an update event"

        for flag, malformed in (
            ("pinned", 1), ("pinned", "false"), ("archived", None),
            ("muted_until_ms", True), ("muted_until_ms", .5), ("muted_until_ms", "0"),
            ("muted_until_ms", 9007199254740992),
        ):
            rejected = primary.request(OPERATIONS[flag], {"conversation_id": CONVERSATION_ID, flag: malformed})
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_input_payload", (
                "Malformed preference update was accepted", flag, rejected["type"],
            )
            assert state(snapshot(primary), primary.actor) == current
        assert not preference_events(secondary), "Malformed update emitted a successful event"

        archived = state(update(primary, "archived", True), primary.actor)
        assert archived == {**current, "archived": True, "version": current["version"] + 1}
        assert len(preference_events(secondary)) == 1
        delivered = bob.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION_ID, "text": "Owned automatic unarchive transaction",
        })
        assert delivered["type"] == "message_deliver"
        automatic = preference_events(secondary)
        assert len(automatic) == 1
        current = state(automatic[0], secondary.actor)
        assert current == {**archived, "archived": False, "version": archived["version"] + 1}
        after_message = snapshot(secondary)
        assert state(after_message, secondary.actor) == current
        general_version = after_message["version"]
        cursor = after_message["messages"][-1]["message_id"]

        with Peer(endpoint) as offline:
            login(offline, "alice", "preferences-offline")
            cached = state(snapshot(offline), offline.actor)
        changed = state(update(primary, "pinned", True), primary.actor)
        with Peer(endpoint) as resumed:
            login(resumed, "alice", "preferences-offline")
            request = {
                "cursors": {CONVERSATION_ID: cursor}, "versions": {CONVERSATION_ID: general_version},
                "preference_versions": {CONVERSATION_ID: cached["version"]},
            }
            delta = resumed.request(MessageType.CONVERSATION_SYNC, request)["payload"]["conversations"]
            assert len(delta) == 1 and state(delta[0], resumed.actor) == changed
            assert not delta[0]["messages"] and not delta[0]["changes"] and not delta[0]["full_snapshot"]
            request["preference_versions"][CONVERSATION_ID] = changed["version"]
            assert resumed.request(MessageType.CONVERSATION_SYNC, request)["payload"]["conversations"] == []
            request["preference_versions"][CONVERSATION_ID] = True
            rejected = resumed.request(MessageType.CONVERSATION_SYNC, request)
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_input_payload"
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as primary:
        login(primary, "alice", "preferences-reloaded")
        assert state(snapshot(primary), primary.actor) == changed


def check_bounds_and_cleanup(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    key = ("u_alice", CONVERSATION_ID)
    app.state.conversation_preference_versions[key] = 2147483647
    app.state.save_runtime_state()
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        login(owner, "alice", "preferences-bounds")
        refused = update(owner, "pinned", True)
        assert refused["type"] == "error" and refused["payload"]["code"] == "unknown"
        assert not app.conversation_flags_service.is_pinned(owner.actor, CONVERSATION_ID)
        assert app.state.conversation_preference_versions[key] == 2147483647
        assert ServerApplication(**storage).state.conversation_preference_versions[key] == 2147483647
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned account deletion failure")):
            failed = owner.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert failed["type"] == "error"
        assert owner.actor in app.state.users and app.state.conversation_preference_versions[key] == 2147483647
        deleted = owner.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert deleted["type"] == "account_delete_response"
    restored = ServerApplication(**storage)
    assert "u_alice" not in restored.state.users
    assert all(owner != "u_alice" for owner, _ in restored.state.conversation_preference_versions)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="conversation-preferences-") as directory:
        for name, storage in (
            ("JSON", {"state_file": str(Path(directory) / "state.json")}),
            ("SQLite", {"db_file": str(Path(directory) / "state.sqlite")}),
        ):
            check_preferences(storage)
            bounds = {"state_file": str(Path(directory) / "bounds.json")} if name == "JSON" else {
                "db_file": str(Path(directory) / "bounds.sqlite"),
            }
            check_bounds_and_cleanup(bounds)
            print(f"[ok] {name} real TCP private preferences, missed delta, automatic archive, strict input, "
                  "rollback/no-op, bounds, account cleanup and restart", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
