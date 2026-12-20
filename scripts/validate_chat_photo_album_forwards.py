"""Atomic ordinary photo-album forwarding over owned real APIs and storage.

Generated PNGs, save/late-authority/ACK faults and concurrent clients are explicit
fixtures. Optional compiled Qt-free SDK checks use witnessed wire faults.
Durable native activation and live PostgreSQL remain separate acceptance work.
"""
from __future__ import annotations

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from copy import deepcopy
from dataclasses import asdict
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_albums import PHOTOS, send as send_album
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_saved_message_groups import expect
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.group_policy import GroupPermission
from server.server.state import ConversationRecord

FORWARD = MessageType.PHOTO_ALBUM_FORWARD_REQUEST
RESPONSE = MessageType.PHOTO_ALBUM_FORWARD_RESPONSE
PUBLIC = ("forwarded_from_conversation_id", "forwarded_from_message_id",
          "forwarded_from_sender_user_id", "forwarded_from_name")
PEER = "conv_alice_bob"


def request(source: str, identifiers: list[str], target: str, key: str, **options) -> dict:
    return {"source_conversation_id": source, "source_message_ids": identifiers,
            "target_conversation_id": target, "request_id": key, **options}


def forward(peer: Peer, data: dict) -> dict:
    return expect(peer, FORWARD, data, RESPONSE)


def denied(peer: Peer, data: dict, code: ErrorCode = ErrorCode.INVALID_INPUT_PAYLOAD) -> None:
    result = peer.request(FORWARD, data)
    assert result["type"] == "error" and result["payload"]["code"] == code.value, result


def bytes_for(peer: Peer, message: dict) -> bytes:
    value = expect(peer, MessageType.ATTACHMENT_FETCH_REQUEST,
                   {"attachment_id": message["attachment_id"]}, "attachment_fetch_response")
    return base64.b64decode(value["content_b64"], validate=True)


def round_trip(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        app.drafts_service.save("u_alice", saved, "Keep forwarding draft")
        draft = app.drafts_service.get("u_alice", saved)
        features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, "account_features_response")
        assert features["photo_album_forward_supported"] is True
        assert features["photo_album_forward_silent_supported"] is True
        for count in (2, 10):
            photos = [PHOTOS[index % 2] for index in range(count)]
            original = send_album(alice, f"group-source-{count}", photos)
            for message in original["messages"]:
                bob.expect_delivery(message["message_id"])
            privacy_flags = ({}, {"drop_author": True},
                             {"drop_author": True, "drop_media_captions": True})
            choices = [dict(flags, **quiet) for quiet in ({}, {"silent": False}, {"silent": True})
                       for flags in privacy_flags]
            for number, flags in enumerate(choices):
                data = request(PEER, original["message_ids"], saved, f"group-forward-{count}-{number}", **flags)
                before_files = set(Path(storage["attachment_dir"]).glob("*.bin"))
                with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saves:
                    result = forward(alice, data)
                    assert saves.call_count == 1
                assert not result["replayed"] and len(result["message_ids"]) == count
                assert result["source_conversation_id"] == PEER and result["source_message_ids"] == original["message_ids"]
                assert result["silent"] is flags.get("silent", False)
                assert all(message["silent"] is flags.get("silent", False)
                           for message in result["messages"])
                assert result["drop_author"] is flags.get("drop_author", False)
                assert result["drop_media_captions"] is flags.get("drop_media_captions", False)
                assert result["message_ids"] == [message["message_id"] for message in result["messages"]]
                groups = {message["grouped_id"] for message in result["messages"]}
                assert len(groups) == 1 and next(iter(groups)) != original["messages"][0]["grouped_id"]
                for before, after, photo in zip(original["messages"], result["messages"], photos):
                    assert after["sender_user_id"] == "u_alice" and after["attachment_id"] == before["attachment_id"]
                    assert bytes_for(alice, after) == photo[1]
                    assert after["text"] == ("" if flags.get("drop_media_captions") else before["text"])
                    assert after["formatting"] == (None if flags.get("drop_media_captions") else before["formatting"])
                    if flags.get("drop_author"):
                        assert not any(after[name] for name in PUBLIC)
                    else:
                        assert after["forwarded_from_message_id"] == before["message_id"]
                    stored = next(row for row in app.state.conversations[saved].messages
                                  if row["message_id"] == after["message_id"])
                    assert stored["saved_source_conversation_id"] == PEER
                    assert stored["saved_source_message_id"] == before["message_id"]
                    assert "saved_source_" not in json.dumps(after)
                snapshot = deepcopy(app.state._runtime_payload())
                with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saves:
                    replay = forward(alice, data)
                    assert saves.call_count == 0
                assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                assert replay["messages"] == result["messages"] and app.state._runtime_payload() == snapshot
                assert set(Path(storage["attachment_dir"]).glob("*.bin")) == before_files
                assert app.drafts_service.get("u_alice", saved) == draft
    return {"counts": [2, 10], "privacy_flags": 3, "silent_choices": ["omitted", False, True], "full_ids_current_members": True,
            "fresh_group_shared_original_bytes_saved_origin_draft": True}


def silent_lifetime(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        source = send_album(alice, "silent-lifetime-source")
        data = request(PEER, source["message_ids"], saved, "silent-lifetime-forward", silent=True)
        result = forward(alice, data)
        assert result["silent"] is True
        # A new forward chooses its own delivery mode, independently of its source.
        audible = forward(alice, request(saved, result["message_ids"], saved, "audible-from-quiet"))
        assert audible["silent"] is False and all(not row["silent"] for row in audible["messages"])
        denied(alice, {**data, "silent": False})
        for index, identifier in enumerate(result["message_ids"]):
            expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                "conversation_id": saved, "message_ids": [identifier], "for_everyone": False,
                "request_id": str(index + 6) * 32,
            }, "message_delete_batch_response")
            before = deepcopy(app.state._runtime_payload())
            replay = forward(alice, data)
            assert replay["replayed"] and replay["silent"] is True
            assert replay["message_ids"] == result["message_ids"]
            assert [row["message_id"] for row in replay["messages"]] == result["message_ids"][index + 1:]
            assert all(row["silent"] is True for row in replay["messages"])
            assert app.state._runtime_payload() == before
    if "state_file" in storage or "db_file" in storage:
        with local_server(ServerApplication(**storage)) as address, Peer(address) as alice:
            alice.login("alice")
            replay = forward(alice, data)
            assert replay["silent"] is True and replay["replayed"] and not replay["messages"]
    return {"quiet_source_new_default_audible": True, "samekey_choice_conflict": True,
            "partial_and_empty_replay_preserves_quiet": True}


def manifest_and_authority(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        source = send_album(alice, "manifest-source")
        another = send_album(alice, "manifest-second")
        data = request(PEER, source["message_ids"], saved, "manifest-forward")
        bad = [[], [source["message_ids"][0]], source["message_ids"] * 6,
               [source["message_ids"][0]] * 2, list(reversed(source["message_ids"])),
               [source["message_ids"][0], another["message_ids"][0]],
               ["msg_1", source["message_ids"][0]], [True, source["message_ids"][0]], None, "photos"]
        for members in bad:
            before = deepcopy(app.state._runtime_payload())
            denied(alice, {**data, "source_message_ids": members})
            assert app.state._runtime_payload() == before
        for options in ({"drop_author": 1}, {"drop_media_captions": True}, {"request_id": None},
                        {"drop_author": True, "drop_media_captions": "true"}, {"actor_user_id": "u_bob"},
                        {"source_conversation_id": ""}, {"request_id": ""},
                        *({"silent": value} for value in (None, 0, 1, "true", [], {}))):
            before = deepcopy(app.state._runtime_payload())
            denied(alice, {**data, **options})
            assert app.state._runtime_payload() == before
        denied(bob, data, ErrorCode.CONVERSATION_ACCESS_DENIED)
        accepted = forward(alice, data)
        for changed in ({"drop_author": True}, {"silent": True}, {"source_message_ids": another["message_ids"]},
                        {"target_conversation_id": PEER}, {"source_conversation_id": saved}):
            denied(alice, {**data, **changed})
        scalar = expect(alice, MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": PEER, "source_message_id": source["message_ids"][0],
            "target_conversation_id": saved, "request_id": "scalar-key-collision",
        }, "message_deliver")
        assert scalar["message_id"]
        denied(alice, {**data, "request_id": "scalar-key-collision"})
        collision = alice.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": PEER, "source_message_id": source["message_ids"][0],
            "target_conversation_id": saved, "request_id": data["request_id"],
        })
        assert collision["type"] == "error"
        assert forward(alice, data)["message_ids"] == accepted["message_ids"]
    return {"malformed_manifests": len(bad), "invalid_options": 13,
            "foreign_samekey_crosskind_conflicts": True}


def atomic_and_late(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.conversations["forward-group"] = ConversationRecord(
        "forward-group", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group",
    )
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        source = send_album(alice, "atomic-source")
        data = request(PEER, source["message_ids"], saved, "atomic-forward")
        before = deepcopy(app.state._runtime_payload())
        sequence = app.chat_service._message_commit_sequence
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned forward batch save fault")):
            denied(alice, data, ErrorCode.UNKNOWN)
        assert app.state._runtime_payload() == before and app.chat_service._message_commit_sequence == sequence
        if "state_file" in storage or "db_file" in storage:
            assert ServerApplication(**storage).state._runtime_payload() == before
        commit = app.chat_service._commit_new_messages
        last = next(row for row in app.state.conversations[PEER].messages
                    if row["message_id"] == source["message_ids"][-1])

        def deleted_last(*args, **options):
            last["deleted"] = True
            return commit(*args, **options)

        target_before = deepcopy(app.state.conversations[saved])
        receipts = dict(app.state.message_send_receipts)
        with patch.object(app.chat_service, "_commit_new_messages", deleted_last):
            denied(alice, data, ErrorCode.MESSAGE_ALREADY_DELETED)
        assert app.state.conversations[saved] == target_before and app.state.message_send_receipts == receipts
        last["deleted"] = False
        assert not forward(alice, data)["replayed"]
        policy = app.chat_service.group_policy("forward-group", "u_bob", None, None, None)[0]
        original_commit = app.chat_service._commit_new_messages

        def denied_photo(*args, **options):
            app.chat_service.group_policy("forward-group", "u_bob",
                policy.allowed & ~int(GroupPermission.PHOTO), 0, policy.revision)
            return original_commit(*args, **options)

        restricted = request(PEER, source["message_ids"], "forward-group", "late-forward-photo")
        with patch.object(app.chat_service, "_commit_new_messages", denied_photo):
            denied(alice, restricted, ErrorCode.GROUP_SEND_FORBIDDEN)
        assert not app.state.conversations["forward-group"].messages
        assert ("u_alice", restricted["request_id"]) not in app.state.message_send_receipts
        original_commit = app.chat_service._commit_new_messages

        def blocked_target(*args, **options):
            app.block_mute_service.block("u_bob", "u_alice")
            return original_commit(*args, **options)

        target_before = deepcopy(app.state.conversations[PEER].messages)
        with patch.object(app.chat_service, "_commit_new_messages", blocked_target):
            denied(alice, {**data, "target_conversation_id": PEER, "request_id": "late-blocked-forward"},
                   ErrorCode.BLOCKED_BY_RECIPIENT)
        assert app.state.conversations[PEER].messages == target_before
        app.block_mute_service.unblock("u_bob", "u_alice")
        source_members = list(app.state.conversations[PEER].participant_user_ids)
        target_before = deepcopy(app.state.conversations[saved].messages)

        def left_source(*args, **options):
            app.state.conversations[PEER].participant_user_ids.remove("u_alice")
            return original_commit(*args, **options)

        with patch.object(app.chat_service, "_commit_new_messages", left_source):
            denied(alice, {**data, "request_id": "late-source-membership"}, ErrorCode.CONVERSATION_ACCESS_DENIED)
        assert app.state.conversations[saved].messages == target_before
        assert ("u_alice", "late-source-membership") not in app.state.message_send_receipts
        app.state.conversations[PEER].participant_user_ids = source_members
        group_members = list(app.state.conversations["forward-group"].participant_user_ids)

        def left_target(*args, **options):
            app.state.conversations["forward-group"].participant_user_ids.remove("u_alice")
            return original_commit(*args, **options)

        with patch.object(app.chat_service, "_commit_new_messages", left_target):
            denied(alice, {**restricted, "request_id": "late-target-membership"},
                   ErrorCode.CONVERSATION_ACCESS_DENIED)
        assert not app.state.conversations["forward-group"].messages
        app.state.conversations["forward-group"].participant_user_ids = group_members
        app.state.conversations["forward-private-new"] = ConversationRecord(
            "forward-private-new", ["u_alice", "u_bob"], peer_kind="user",
        )

        def private_target(*args, **options):
            app.state.account_features.setdefault("u_bob", {})["premium"] = True
            app.chat_service.update_message_privacy("u_bob", {"audience": "contacts_or_premium", "revision": 0})
            return original_commit(*args, **options)

        with patch.object(app.chat_service, "_commit_new_messages", private_target):
            denied(alice, {**data, "target_conversation_id": "forward-private-new",
                           "request_id": "late-private-forward"}, ErrorCode.MESSAGES_RESTRICTED)
        assert not app.state.conversations["forward-private-new"].messages
        assert ("u_alice", "late-private-forward") not in app.state.message_send_receipts
    return {"one_save_whole_batch_rollback": True, "last_source_rechecked": True,
            "late_target_photo_policy_block_rechecked": True,
            "late_source_target_membership_and_message_privacy": True}


def replay_and_lifetime(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        source = send_album(alice, "private-source", conversation_id=saved)
        data = request(saved, source["message_ids"], PEER, "public-forward")
        result = forward(alice, data)
        for message, photo in zip(result["messages"], PHOTOS):
            assert bob.expect_delivery(message["message_id"]) == message
            assert bytes_for(bob, message) == photo[1]
        ids = result["message_ids"]
        expect(alice, MessageType.MESSAGE_EDIT, {"conversation_id": PEER, "message_id": ids[0],
                                               "text": "Current forwarded edit"}, "message_edited")
        for identifier in source["message_ids"]:
            expect(alice, MessageType.MESSAGE_DELETE, {"conversation_id": saved, "message_id": identifier}, "message_deleted")
        replay = forward(alice, data)
        assert replay["replayed"] and replay["message_ids"] == ids
        assert replay["messages"][0]["text"] == "Current forwarded edit"
        for message, photo in zip(replay["messages"], PHOTOS):
            assert bytes_for(bob, message) == photo[1]
        expect(alice, MessageType.MESSAGE_DELETE, {"conversation_id": PEER, "message_id": ids[0]}, "message_deleted")
        subset = forward(alice, data)
        assert subset["message_ids"] == ids and [row["message_id"] for row in subset["messages"]] == ids[1:]
        expect(alice, MessageType.MESSAGE_DELETE, {"conversation_id": PEER, "message_id": ids[1]}, "message_deleted")
        before = deepcopy(app.state._runtime_payload())
        empty = forward(alice, data)
        assert empty["replayed"] and empty["message_ids"] == ids and empty["messages"] == []
        assert app.state._runtime_payload() == before
        public = send_album(alice, "hidden-visible-source")
        bob_saved = open_chat(bob, bob.actor)["conversation_id"]
        app.block_mute_service.block("u_alice", "u_bob")
        anonymous = forward(bob, request(PEER, public["message_ids"], bob_saved, "privacy-group-forward"))
        for message in anonymous["messages"]:
            assert message["forwarded_from_name"]
            assert not any(message[name] for name in PUBLIC[:3])
        app.block_mute_service.unblock("u_alice", "u_bob")
        again = forward(bob, request(bob_saved, anonymous["message_ids"], PEER, "privacy-group-reforward"))
        for message in again["messages"]:
            delivered = alice.expect_delivery(message["message_id"])
            assert delivered["forwarded_from_name"] == anonymous["messages"][0]["forwarded_from_name"]
            assert not any(delivered[name] for name in PUBLIC[:3]) and "saved_source_" not in json.dumps(delivered)
        expect(bob, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": PEER, "message_ids": public["message_ids"], "for_everyone": False,
            "request_id": "f" * 32,
        }, "message_delete_batch_response")
        before = deepcopy(app.state._runtime_payload())
        denied(bob, request(PEER, public["message_ids"], bob_saved, "hidden-source-denied"), ErrorCode.UNKNOWN_MESSAGE)
        assert app.state._runtime_payload() == before
        hidden_data = request(PEER, public["message_ids"], saved, "hidden-target-replay")
        hidden = forward(alice, hidden_data)
        for index, identifier in enumerate(hidden["message_ids"]):
            expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                "conversation_id": saved, "message_ids": [identifier], "for_everyone": False,
                "request_id": str(index + 1) * 32,
            }, "message_delete_batch_response")
            before = deepcopy(app.state._runtime_payload())
            current = forward(alice, hidden_data)
            assert current["message_ids"] == hidden["message_ids"]
            assert [row["message_id"] for row in current["messages"]] == hidden["message_ids"][index + 1:]
            assert app.state._runtime_payload() == before
        app.state.conversations["forward-owned-source"] = ConversationRecord(
            "forward-owned-source", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group",
        )
        owned_source = send_album(alice, "owned-group-source", conversation_id="forward-owned-source")
        owned_request = request("forward-owned-source", owned_source["message_ids"], saved, "owned-group-copy")
        owned = forward(alice, owned_request)
        expect(alice, MessageType.CONVERSATION_LEAVE_REQUEST,
               {"conversation_id": "forward-owned-source", "confirmed": True}, "conversation_updated")
        before = deepcopy(app.state._runtime_payload())
        assert forward(alice, owned_request)["message_ids"] == owned["message_ids"]
        assert app.state._runtime_payload() == before
        denied(alice, {**owned_request, "request_id": "new-unowned-group-copy"},
               ErrorCode.CONVERSATION_ACCESS_DENIED)
    return {"source_deletion_retains_recipient_bytes": True, "edited_partial_empty_receipt_replay": True,
            "local_hidden_source_and_target_subset": True, "private_author_reforward_no_source_leak": True,
            "receipt_replay_after_source_membership_loss": True}


def concurrent_and_delta(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        source = send_album(alice, "concurrent-source", conversation_id=saved)
        data = request(saved, source["message_ids"], PEER, "concurrent-forward")
        sequence = app.state.conversations[PEER].change_seq
        cursor = app.state.conversations[PEER].messages[-1]["message_id"]
        fanout = app._fanout_to_conversation
        pushed = []

        def observed(**options):
            if options["message_type"] == MessageType.MESSAGE_DELIVER:
                pushed.append(options["payload"].message_id)
            return fanout(**options)

        def run(_: int) -> dict:
            with Peer(address) as peer:
                peer.login("alice")
                return forward(peer, data)

        with patch.object(app, "_fanout_to_conversation", observed), ThreadPoolExecutor(max_workers=4) as pool:
            results = list(pool.map(run, range(4)))
        identifiers = results[0]["message_ids"]
        assert len({tuple(item["message_ids"]) for item in results}) == 1
        assert sum(not item["replayed"] for item in results) == 1 and pushed == identifiers
        for identifier in identifiers:
            bob.expect_delivery(identifier)
        synced = expect(bob, MessageType.CONVERSATION_SYNC, {"conversation_ids": [PEER],
            "cursors": {PEER: cursor}, "versions": {PEER: sequence}}, "conversation_sync")
        room = next(row for row in synced["conversations"] if row["conversation_id"] == PEER)
        assert [row["message_id"] for row in room["messages"]] == identifiers
        assert [row["message_id"] for row in room["changes"] if row["kind"] == "message_deliver"] == identifiers
    return {"four_real_sessions_one_commit_and_member_fanout": True, "missed_delta_complete_album": True}


def lost_ack(storage: dict) -> dict:
    app = ServerApplication(**storage)
    dropped = []

    def configure(server) -> None:
        nonlocal dropped
        dropped = drop_first_reply(server, lambda frame: frame.get("type") == RESPONSE.value, "request_id")

    with local_server(app, configure) as address:
        with Peer(address) as alice:
            alice.login("alice")
            saved = open_chat(alice, alice.actor)["conversation_id"]
            source = send_album(alice, "lost-forward-source")
            data = request(PEER, source["message_ids"], saved, "lost-forward-ack")
            try:
                forward(alice, data)
            except TimeoutError:
                pass
            else:
                raise AssertionError("Owned committed forward ACK was not dropped")
        assert dropped == [data["request_id"]]
        before = deepcopy(app.state._runtime_payload())
        with Peer(address) as resumed:
            # Reconnect the accepted session. A new login itself writes session
            # metadata, which is unrelated to replay's no-write guarantee.
            resumed.credential, resumed.actor = alice.credential, alice.actor
            result = forward(resumed, data)
            assert result["replayed"] and len(result["message_ids"]) == 2
        after = app.state._runtime_payload()
        assert after == before, [name for name in before if before[name] != after[name]]
    return {"committed_ack_loss_same_operation_no_new_rows": True}


def serve(pipe, storage: dict, drop: bool) -> None:
    try:
        app = ServerApplication(**storage)
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            dropped = drop_first_reply(server, lambda frame: frame.get("type") == RESPONSE.value,
                                       "request_id") if drop else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send((server.server_address[1], os.getpid()))
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send(list(dropped))
    finally:
        pipe.close()


@contextmanager
def process_service(storage: dict, drop: bool = False):
    parent, child = multiprocessing.get_context("spawn").Pipe()
    process = multiprocessing.get_context("spawn").Process(target=serve, args=(child, storage, drop))
    process.start()
    child.close()
    try:
        assert parent.poll(15)
        port, pid = parent.recv()
        result = {"address": ("127.0.0.1", port), "pid": pid}
        yield result
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0
        assert parent.poll(2)
        result["dropped"] = parent.recv()
        parent.close()


def restart(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        source = send_album(alice, "restart-forward-source", conversation_id=saved)
        data = request(saved, source["message_ids"], PEER, "restart-forward-once")
    with process_service(storage, True) as first:
        with Peer(first["address"]) as alice:
            alice.login("alice")
            try:
                forward(alice, data)
            except TimeoutError:
                pass
            else:
                raise AssertionError("Owned process forward ACK was not dropped")
    assert first["dropped"] == [data["request_id"]]
    before = dict(ServerApplication(**storage).state.message_send_receipts)
    with process_service(storage) as second:
        with Peer(second["address"]) as alice, Peer(second["address"]) as bob:
            alice.login("alice")
            bob.login("bob")
            result = forward(alice, data)
            assert result["replayed"] and len(result["message_ids"]) == 2
            for message, photo in zip(result["messages"], PHOTOS):
                assert bytes_for(bob, message) == photo[1]
    assert first["pid"] != second["pid"]
    assert ServerApplication(**storage).state.message_send_receipts == before
    return {"pids": [first["pid"], second["pid"]], "message_ids": result["message_ids"],
            "real_process_ack_loss_receipts_and_recipient_bytes": True}


def verify_sdk(binary: Path, directory: Path) -> dict:
    directory.mkdir(parents=True, exist_ok=False)
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    fixtures = []
    for name, content, _, _ in PHOTOS:
        path = directory / name
        path.write_bytes(content)
        fixtures.append(str(path.resolve()))

    def run(address, mode, manifest, label=None):
        path = directory / ((label or mode) + "-manifest.json")
        path.write_text(json.dumps(manifest), encoding="utf-8")
        result = subprocess.run([str(binary), str(address[1]), mode, str(path.resolve()), *fixtures],
                                capture_output=True, text=True, timeout=60)
        (directory / ((label or mode) + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (mode, result.stdout, result.stderr)

    def seed(app, address, count=2, private=False, reforward=False):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            saved = open_chat(alice, alice.actor)["conversation_id"]
            source = send_album(bob if private else alice, "sdk-forward-source",
                                [PHOTOS[index % 2] for index in range(count)])
            if reforward:
                origin = source["message_ids"]
                source = forward(alice, request(PEER, origin, saved, "sdk-reforward-source"))
                assert all(row["forwarded_from_message_id"] == identifier
                           for row, identifier in zip(source["messages"], origin))
                result = {"source": saved, "target": PEER, "ids": source["message_ids"]}
            else:
                result = {"source": PEER, "target": saved, "ids": source["message_ids"]}
            if private:
                app.block_mute_service.block("u_bob", "u_alice")
            app.drafts_service.save("u_alice", result["target"], "Keep SDK forward draft")
            return result

    mutations = {
        "key": lambda b: b.update(request_id="foreign-key"),
        "peer": lambda b: b.update(conversation_id=PEER),
        "source": lambda b: b.update(source_conversation_id="foreign-source"),
        "source-order": lambda b: b["source_message_ids"].reverse(),
        "source-count": lambda b: b["source_message_ids"].pop(),
        "source-type": lambda b: b["source_message_ids"].__setitem__(0, 12),
        "author": lambda b: b.update(drop_author="false"),
        "captions": lambda b: b.update(drop_media_captions=True),
        "replay": lambda b: b.update(replayed="false"),
        "ids-count": lambda b: b["message_ids"].pop(),
        "ids-duplicate": lambda b: b["message_ids"].__setitem__(1, b["message_ids"][0]),
        "ids-type": lambda b: b["message_ids"].__setitem__(0, 1),
        "local-id": lambda b: b["message_ids"].__setitem__(0, "local_pending"),
        "source-id": lambda b: b.update(message_ids=b["source_message_ids"]),
        "missing-members": lambda b: b["messages"].pop(),
        "member-order": lambda b: b["messages"].reverse(),
        "member-id": lambda b: b["messages"][0].update(message_id="foreign-message"),
        "member-actor": lambda b: b["messages"][0].update(sender_user_id="u_bob"),
        "member-peer": lambda b: b["messages"][0].update(conversation_id=PEER),
        "size": lambda b: b["messages"][0].update(size_bytes=0),
        "fractional-size": lambda b: b["messages"][0].update(size_bytes=1.5),
        "group": lambda b: b["messages"][0].update(grouped_id=""),
        "split-group": lambda b: b["messages"][1].update(grouped_id="media_group_" + "0" * 32),
        "format": lambda b: b["messages"][0].update(formatting={"spans": [{"offset": 0, "length": 0, "tags": "**"}], "blocks": []}),
        "missing-format": lambda b: b["messages"][0].pop("formatting"),
        "kind": lambda b: b["messages"][0].update(contact_card={}),
        "schedule": lambda b: b["messages"][0].update(scheduled_at_ms=1e100),
        "mime": lambda b: b["messages"][0].update(mime_type="video/mp4"),
        "attachment": lambda b: b["messages"][0].update(attachment_id="pending"),
        "text-type": lambda b: b["messages"][0].update(text=13),
        "origin-type": lambda b: b["messages"][0].update(forwarded_from_name=13),
        "origin-partial": lambda b: b["messages"][0].update(forwarded_from_sender_user_id=""),
        "origin-union": lambda b: b["messages"][0].update(forwarded_from_name="Foreign name"),
        "origin-missing": lambda b: b["messages"][0].update(**{key: "" for key in PUBLIC}),
        "leaked-author": lambda b: b["messages"][0].update(forwarded_from_name="Leaked origin"),
        "retained-caption": lambda b: b["messages"][0].update(text="Retained caption"),
        "retained-format": lambda b: b["messages"][0].update(formatting={"spans": [{"offset": 0, "length": 1, "tags": "**"}], "blocks": []}),
        "reply": lambda b: b["messages"][0].update(reply_to_message_id="msg_1"),
        "story": lambda b: b["messages"][0].update(story_reply_to_id="foreign-story"),
        "quiet-top-type": lambda b: b.update(silent="true"),
        "quiet-top-choice": lambda b: b.update(silent=not silent),
        "quiet-member-type": lambda b: b["messages"][0].update(silent="true"),
        "quiet-member-choice": lambda b: b["messages"][0].update(silent=not silent),
    }
    modes = ["normal", "ten", "drop-author", "drop-captions", "name-only", "reforward", "freeze",
             "invalid-input", "rebind-user", "rebind-session", "drop", "forward-only-capability",
             "cap-missing", "cap-false", "cap-malformed", "cap-foreign"]
    modes += ["bad-" + name for name in mutations]
    modes += ["bad-envelope-actor", "bad-envelope-session", "bad-type"]
    rows = []
    quiet_modes = ["normal", "ten", "drop-author", "drop-captions", "freeze", "drop",
                   "cap-quiet-missing", "cap-quiet-false", "cap-quiet-malformed",
                   "bad-quiet-missing", "bad-quiet-top-type", "bad-quiet-top-choice",
                   "bad-quiet-member-type", "bad-quiet-member-choice"]
    for mode, silent in [(mode, False) for mode in modes] + [(mode, True) for mode in quiet_modes]:
        label = ("silent-" if silent else "") + mode
        app = ServerApplication()
        calls, witnessed, dropped = [], [], []
        with local_server(app) as address:
            manifest = seed(app, address, 10 if mode == "ten" else 2,
                            private=mode == "name-only", reforward=mode == "reforward")
        manifest["silent"] = silent
        before = deepcopy(app.state.message_send_receipts)
        draft = app.drafts_service.get("u_alice", manifest["target"])
        dispatch = app.dispatch

        def mutate(message, **options):
            result = dispatch(message, **options)
            if message.get("type") == FORWARD.value:
                calls.append(deepcopy(message["payload"]))
            target = ("account_features_response" if mode.startswith("cap-") or mode == "forward-only-capability"
                      else RESPONSE.value if mode.startswith("bad-") else "")
            if result.get("type") != target or witnessed:
                return result
            result = deepcopy(result)
            body = result["payload"]
            if mode.startswith("cap-quiet-"):
                if mode == "cap-quiet-missing":
                    body.pop("photo_album_forward_silent_supported")
                else:
                    body["photo_album_forward_silent_supported"] = False if mode == "cap-quiet-false" else "true"
            elif mode == "bad-quiet-missing":
                body.pop("silent")
            elif mode == "cap-missing":
                body.pop("photo_album_forward_supported")
            elif mode == "cap-false":
                body["photo_album_forward_supported"] = False
            elif mode == "cap-malformed":
                body["photo_album_forward_supported"] = "true"
            elif mode == "cap-foreign":
                body["user_id"] = "u_bob"
            elif mode == "forward-only-capability":
                for key in ("photo_album_send_supported", "media_send_once_supported", "media_send_clear_draft_supported"):
                    body.pop(key)
            elif mode == "bad-envelope-actor":
                result["actor_user_id"] = "u_bob"
            elif mode == "bad-envelope-session":
                result["session_id"] = "foreign-session"
            elif mode == "bad-type":
                result["type"] = "message_deliver"
            else:
                mutations[mode.removeprefix("bad-")](body)
            witnessed.append(mode)
            return result

        def configure(server):
            nonlocal dropped
            if mode == "drop":
                dropped = drop_first_reply(server, lambda frame: frame.get("type") == RESPONSE.value, "request_id")

        with patch.object(app, "dispatch", side_effect=mutate), local_server(app, configure) as address:
            run(address, mode, manifest, label)
        if mode.startswith(("bad-", "cap-")) or mode == "forward-only-capability":
            assert witnessed == [mode], (mode, witnessed)
        if mode.startswith(("cap-", "rebind-")) or mode == "invalid-input":
            assert not calls and app.state.message_send_receipts == before
        else:
            assert calls and all(call == request(manifest["source"], manifest["ids"], manifest["target"],
                "sdk.photo.album.forward", drop_author=mode in ("drop-author", "drop-captions",
                    "bad-leaked-author", "bad-retained-caption", "bad-retained-format"),
                drop_media_captions=mode in ("drop-captions", "bad-retained-caption", "bad-retained-format"),
                **({"silent": True} if silent else {})) for call in calls)
            receipt = app.state.message_send_receipts[("u_alice", "sdk.photo.album.forward")]
            assert len(receipt.message_ids) == len(manifest["ids"])
            assert len(app.state.message_send_receipts) == len(before) + 1
        assert app.drafts_service.get("u_alice", manifest["target"]) == draft
        if mode == "drop":
            assert dropped == ["sdk.photo.album.forward"] and len(calls) == 2
        rows.append({"mode": mode, "silent": silent, "passed": True, "wire_fault_witnessed": witnessed,
                     "forward_calls": len(calls), "dropped_replies": len(dropped)})
        (directory / "completed.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
        print("[ok] photo album forward SDK", label, flush=True)
    processes = []
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-forward-sdk-restart-") as temporary:
            root = Path(temporary)
            storage = {"attachment_dir": str(root / "blobs")}
            storage["state_file" if backend == "json" else "db_file"] = str(root / "state")
            app = ServerApplication(**storage)
            with local_server(app) as address:
                manifest = seed(app, address)
            with process_service(storage, True) as first:
                run(first["address"], "process-drop-create", manifest, backend + "-process-drop-create")
            assert first["dropped"] == ["sdk.photo.album.forward"]
            receipt = ServerApplication(**storage).state.message_send_receipts[("u_alice", "sdk.photo.album.forward")]
            with process_service(storage) as second:
                run(second["address"], "process-replay", manifest, backend + "-process-replay")
            assert first["pid"] != second["pid"]
            assert ServerApplication(**storage).state.message_send_receipts[("u_alice", "sdk.photo.album.forward")] == receipt
            processes.append({"backend": backend, "pids": [first["pid"], second["pid"]], "same_receipt": True})
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
    result = {"passed": True, "binary_sha256": digest, "modes": rows, "process_restarts": processes,
              "boundary": "Real compiled Qt-free SDK/TCP/JSON/SQLite; generated PNG, metadata subclass and witnessed wire/ACK fixtures. No durable native/full-feature/livePG/stage acceptance."}
    (directory / "proof.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=("round_trip", "manifest_and_authority",
        "atomic_and_late", "replay_and_lifetime", "concurrent_and_delta", "lost_ack", "restart", "silent_lifetime"))
    parser.add_argument("--backend", action="append", choices=("memory", "json", "sqlite"))
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and not args.sdk_binary:
        parser.error("--sdk-only requires --sdk-binary")
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    if args.sdk_only:
        verify_sdk(args.sdk_binary, args.evidence_dir / "sdk")
        return
    names = ("round_trip", "manifest_and_authority", "atomic_and_late", "replay_and_lifetime",
             "concurrent_and_delta", "lost_ack", "restart", "silent_lifetime")
    records = []
    for backend in args.backend or ("memory", "json", "sqlite"):
        for name in names:
            if (args.case and name not in args.case) or (name == "restart" and backend == "memory"):
                continue
            with tempfile.TemporaryDirectory(prefix="owned-photo-forward-") as temporary:
                root = Path(temporary)
                storage = {"attachment_dir": str(root / "blobs")}
                if backend == "json":
                    storage["state_file"] = str(root / "state.json")
                elif backend == "sqlite":
                    storage["db_file"] = str(root / "state.sqlite")
                result = globals()[name](storage)
            records.append({"backend": backend, "case": name, "passed": True, "result": result})
            (args.evidence_dir / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok]", backend, name, flush=True)
    assert records
    sdk = verify_sdk(args.sdk_binary, args.evidence_dir / "sdk") if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps({"passed": True, "cases": records, "sdk": sdk,
        "boundary": "Real owned TCP/memory/JSON/SQLite; explicit PNG/save/late-authority/ACK fixtures. SDK accepted only when compiled binary supplied; no native/whole-feature/livePG/stage acceptance."}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
