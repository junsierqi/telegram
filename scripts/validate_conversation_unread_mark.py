"""Verify durable private manual unread reminders without invented message counts."""

from __future__ import annotations

import sys
import tempfile
import threading
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_conversation_flag_transactions import ObservedLock
from scripts.validate_conversation_preferences import preference_events, snapshot, state
from scripts.validate_conversation_unread_state import login
from server.server.app import ServerApplication
from server.server.protocol import MessageType, ServiceError
from server.server.state import ConversationRecord

PEER = "conv_alice_bob"


def mark(peer: Peer, value: bool, conversation_id: str = PEER) -> dict:
    return peer.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST, {
        "conversation_id": conversation_id, "unread_mark": value,
    })


def read(peer: Peer, message_id: str) -> dict:
    return peer.request(MessageType.MESSAGE_READ, {"conversation_id": PEER, "message_id": message_id})


def current(peer: Peer) -> dict:
    return state(snapshot(peer), peer.actor)


def verify(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    app.state.conversations["owned-empty-unread"] = ConversationRecord(
        conversation_id="owned-empty-unread", participant_user_ids=["u_alice"], title="Owned empty",
        peer_kind="group", roles={"u_alice": "owner"}, messages=[],
    )
    app.state.save_runtime_state()
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as other, Peer(endpoint) as bob:
        login(owner, "alice", "manual-unread-owner")
        login(other, "alice", "manual-unread-other")
        login(bob, "bob", "manual-unread-bob")
        sent = bob.request(MessageType.MESSAGE_SEND, {"conversation_id": PEER, "text": "Owned reminder baseline"})
        message_id = sent["payload"]["message_id"]
        assert read(owner, message_id)["type"] == "message_read_update"
        baseline = snapshot(owner)
        before = state(baseline, owner.actor)
        assert before.get("unread_mark") is False, "Canonical state lacks the independent manual unread flag"
        assert baseline["unread_count"] == 0
        marker = dict(app.state.conversations[PEER].read_markers)
        general_version = baseline["version"]
        preference_events(other)
        preference_events(bob)

        reply = mark(owner, True)
        assert reply["type"] == "conversation_unread_mark_update_response"
        marked = state(reply, owner.actor)
        assert marked == {**before, "unread_mark": True, "version": before["version"] + 1}
        assert snapshot(owner)["unread_count"] == 0 and snapshot(owner)["version"] == general_version
        assert app.state.conversations[PEER].read_markers == marker, "Manual reminder rewound actual reads"
        events = preference_events(other)
        assert len(events) == 1 and state(events[0], other.actor) == marked
        assert not preference_events(bob), "Private manual mark leaked to another participant"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("manual no-op must not save")) as save:
            assert state(mark(owner, True), owner.actor) == marked
            save.assert_not_called()
        assert not preference_events(other)
        for invalid in (None, 0, 1, -1, "true", [], {}):
            rejected = owner.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST, {
                "conversation_id": PEER, "unread_mark": invalid,
            })
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_input_payload"
        missing = owner.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST, {"conversation_id": PEER})
        assert missing["type"] == "error" and missing["payload"]["code"] == "invalid_input_payload"
        denied = mark(bob, True, "owned-empty-unread")
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_access_denied"
        unknown = mark(owner, True, "owned-missing-unread")
        assert unknown["type"] == "error" and unknown["payload"]["code"] == "unknown_conversation"
        assert current(owner) == marked and not preference_events(other)

        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned manual clear failure")):
            refused = mark(owner, False)
        assert refused["type"] == "error" and refused["payload"]["code"] == "unknown"
        assert current(owner) == marked and not preference_events(other)
        restored = ServerApplication(**storage)
        assert PEER in restored.state.conversation_unread_marks[owner.actor]
        assert restored.state.conversation_preference_versions[(owner.actor, PEER)] == marked["version"]

        # Reading the same already-read message must still clear a manual mark,
        # with mark and receipt transaction failure leaving both domains intact.
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned read clear failure")):
            refused = read(owner, message_id)
        assert refused["type"] == "error" and refused["payload"]["code"] == "unknown"
        assert current(owner) == marked and app.state.conversations[PEER].read_markers == marker
        assert not preference_events(other)
        receipt = read(owner, message_id)
        assert receipt["type"] == "message_read_update"
        cleared = state(receipt, owner.actor)
        assert cleared == {**marked, "unread_mark": False, "version": marked["version"] + 1}
        assert current(other) == cleared and snapshot(other)["unread_count"] == 0
        assert snapshot(other)["version"] == general_version
        assert len(preference_events(other)) == 1

        marked = state(mark(owner, True), owner.actor)
        sent = bob.request(MessageType.MESSAGE_SEND, {"conversation_id": PEER, "text": "Owned new actual unread"})
        newer = sent["payload"]["message_id"]
        assert snapshot(owner)["unread_count"] == 1 and current(owner) == marked
        preference_events(other)
        previous = app.state.conversations[PEER].read_markers.copy()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned atomic read and flag failure")):
            refused = read(owner, newer)
        assert refused["type"] == "error"
        assert current(owner) == marked and snapshot(owner)["unread_count"] == 1
        assert app.state.conversations[PEER].read_markers == previous
        restored = ServerApplication(**storage)
        assert PEER in restored.state.conversation_unread_marks[owner.actor]
        assert restored.state.conversations[PEER].read_markers == previous
        receipt = read(owner, newer)
        assert receipt["type"] == "message_read_update" and not state(receipt, owner.actor)["unread_mark"]
        assert snapshot(other)["unread_count"] == 0
        assert app.state.conversations[PEER].read_markers[owner.actor] == newer
        preference_events(other)

        for value in (True, False):
            empty = mark(owner, value, "owned-empty-unread")
            assert empty["type"] == "conversation_unread_mark_update_response"
            assert empty["preferences_state"]["unread_mark"] is value
        with Peer(endpoint) as offline:
            login(offline, "alice", "manual-unread-offline")
            cached = current(offline)
        changed = state(mark(owner, True), owner.actor)
        baseline = snapshot(owner)
        with Peer(endpoint) as resumed:
            login(resumed, "alice", "manual-unread-offline")
            request = {"cursors": {PEER: newer}, "versions": {PEER: baseline["version"]},
                       "preference_versions": {PEER: cached["version"]}, "conversation_ids": [PEER]}
            delta = resumed.request(MessageType.CONVERSATION_SYNC, request)["payload"]["conversations"]
            assert len(delta) == 1 and state(delta[0], resumed.actor) == changed
            assert not delta[0]["messages"] and not delta[0]["changes"] and not delta[0]["full_snapshot"]
            assert delta[0]["unread_count"] == 0
            request["preference_versions"][PEER] = changed["version"]
            assert not resumed.request(MessageType.CONVERSATION_SYNC, request)["payload"]["conversations"]
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as owner:
        login(owner, "alice", "manual-unread-reloaded")
        assert current(owner) == changed and snapshot(owner)["unread_count"] == 0


def verify_cleanup(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    saved, _ = app.chat_service.open_direct("u_alice", "u_alice")
    app.chat_service.set_unread_mark(saved.conversation_id, "u_alice", True)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned saved removal failure")):
        try:
            app.chat_service.clear_saved_messages(saved.conversation_id, "u_alice", True)
        except ServiceError:
            pass
        else:
            raise AssertionError("Failed saved removal was reported successful")
    assert saved.conversation_id in app.state.conversation_unread_marks["u_alice"]
    app.chat_service.clear_saved_messages(saved.conversation_id, "u_alice", True)
    assert saved.conversation_id not in app.state.conversation_unread_marks.get("u_alice", ())
    channel = "owned-manual-unread-channel"
    app.state.conversations[channel] = ConversationRecord(
        conversation_id=channel, participant_user_ids=["u_alice", "u_bob"], title="Owned marked channel",
        peer_kind="channel", roles={"u_alice": "owner", "u_bob": "member"}, messages=[],
    )
    for actor in ("u_alice", "u_bob"):
        app.chat_service.set_unread_mark(channel, actor, True)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned channel removal failure")):
        try:
            app.chat_service.delete_channel(channel, "u_alice", True)
        except ServiceError:
            pass
        else:
            raise AssertionError("Failed marked channel removal was reported successful")
    assert all(channel in app.state.conversation_unread_marks[actor] for actor in ("u_alice", "u_bob"))
    app.chat_service.delete_channel(channel, "u_alice", True)
    assert all(channel not in peers for peers in app.state.conversation_unread_marks.values())
    assert all(peer != channel for _, peer in app.state.conversation_preference_versions)
    app.chat_service.set_unread_mark(PEER, "u_alice", True)
    app.state.conversation_preference_versions[("u_alice", PEER)] = 2147483647
    app.state.save_runtime_state()
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        login(owner, "alice", "manual-unread-bounds")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned bounded no-op")) as save:
            assert mark(owner, True)["preferences_state"]["version"] == 2147483647
            save.assert_not_called()
        denied = mark(owner, False)
        assert denied["type"] == "error" and current(owner)["unread_mark"]
        assert current(owner)["version"] == 2147483647
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned deletion failure")):
            denied = owner.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert denied["type"] == "error" and PEER in app.state.conversation_unread_marks[owner.actor]
        deleted = owner.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert deleted["type"] == "account_delete_response"
    restored = ServerApplication(**storage)
    assert "u_alice" not in restored.state.conversation_unread_marks
    assert all(owner != "u_alice" for owner, _ in restored.state.conversation_preference_versions)


def verify_removal_publication(storage: dict[str, str], kind: str) -> None:
    app = ServerApplication(**storage)
    if kind == "saved":
        descriptor, _ = app.chat_service.open_direct("u_alice", "u_alice")
        peer = descriptor.conversation_id
    else:
        peer = "owned-removal-publication-channel"
        app.state.conversations[peer] = ConversationRecord(
            conversation_id=peer, participant_user_ids=["u_alice"], title="Owned removal publication",
            peer_kind="channel", roles={"u_alice": "owner"}, messages=[],
        )
    app.chat_service.set_unread_mark(peer, "u_alice", True)
    original_save = app.state.save_runtime_state
    staged = threading.Event()
    release = threading.Event()
    failed = threading.Event()
    errors: list[str] = []
    persistence = ObservedLock(app.state._persistence_lock, "unread-removal-snapshot")

    def refuse_owned_save() -> None:
        staged.set()
        assert release.wait(5), "Owned removal save barrier was not released"
        raise OSError("Owned removal interrupted before persistence")

    def remove() -> None:
        try:
            if kind == "saved":
                app.chat_service.clear_saved_messages(peer, "u_alice", True)
            else:
                app.chat_service.delete_channel(peer, "u_alice", True)
        except ServiceError:
            failed.set()
        except (AssertionError, RuntimeError, OSError, ValueError) as error:
            errors.append(type(error).__name__ + ": " + str(error))

    def save_snapshot() -> None:
        try:
            original_save()
        except (RuntimeError, OSError, ValueError) as error:
            errors.append(type(error).__name__ + ": " + str(error))

    with (
        patch.object(app.state, "_persistence_lock", persistence),
        patch.object(app.state, "save_runtime_state", side_effect=refuse_owned_save),
    ):
        removal = threading.Thread(target=remove, name="unread-owned-removal", daemon=True)
        snapshotter = threading.Thread(target=save_snapshot, name="unread-removal-snapshot", daemon=True)
        removal.start()
        try:
            assert staged.wait(5), "Actual removal did not reach the owned persistence barrier"
            snapshotter.start()
            assert persistence.attempted.wait(5), "Actual snapshot did not attempt persistence"
        finally:
            release.set()
            removal.join(timeout=5)
            if snapshotter.ident is not None:
                snapshotter.join(timeout=5)
        assert not removal.is_alive() and not snapshotter.is_alive() and failed.is_set() and not errors, errors
    restored = ServerApplication(**storage)
    proof = {"kind": kind, "snapshot_blocked": persistence.blocked.is_set(),
             "memory_peer": peer in app.state.conversations, "durable_peer": peer in restored.state.conversations,
             "durable_mark": peer in restored.state.conversation_unread_marks.get("u_alice", ())}
    assert all(value for key, value in proof.items() if key != "kind"), proof


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="conversation-unread-mark-") as directory:
        for name, key, suffix in (("JSON", "state_file", ".json"), ("SQLite", "db_file", ".sqlite")):
            verify({key: str(Path(directory) / ("state" + suffix))})
            verify_cleanup({key: str(Path(directory) / ("cleanup" + suffix))})
            for kind in ("saved", "channel"):
                verify_removal_publication({key: str(Path(directory) / ("publication-" + kind + suffix))}, kind)
            print(f"[ok] {name} actual private manual unread, real counts/receipts, atomic read clear, "
                  "rollback/no-op, strict input, missed delta, empty history, bounds, cleanup and reload", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
