"""Actual scoped Bot mark-read, canonical state, safe upgrades and strict Qt-free SDK."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_execution import fixture, connections, incoming, events
from scripts.validate_business_bots import payload, error
from scripts.validate_connection_resume import Peer, local_server, drop_first_reply
from server.server.app import ServerApplication
from server.server.protocol import MessageType

READ = MessageType.BUSINESS_BOT_MARK_READ_REQUEST
RESPONSE = "business_bot_mark_read_response"


def intent(connection: dict, message_id: str, **extra) -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "pause_revision": connection["pause_revision"], "conversation_id": CHAT,
            "message_id": message_id, **extra}


def read_state(app: ServerApplication) -> dict:
    conversation = app.state.conversations[CHAT]
    return deepcopy({"markers": conversation.read_markers, "messages": conversation.messages,
        "changes": conversation.changes, "seq": conversation.change_seq,
        "marks": app.state.conversation_unread_marks,
        "versions": app.state.conversation_preference_versions,
        "features": app.state.account_features})


def child(options, registrations, target, expected, ready, release):
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connection = connections(bot)["connections"][0]
        assert app.state.conversations[CHAT].read_markers["u_alice"] == expected
        assert app.business_bots.get("u_alice")["execution_permissions"] == 7
        reply = payload(bot.request(READ, intent(connection, target)), RESPONSE)
        assert not reply["changed"] and reply["last_read_message_id"] == expected
        ready.put({"pid": os.getpid(), "parent": os.getppid(), "marker": expected})
        assert release.wait(25)


def read_target(peer: Peer, text: str, media_kind: str | None = None) -> dict:
    if media_kind is None:
        return incoming(peer, text)
    from scripts.validate_business_bot_media_deletion_events import post_media
    return post_media(peer, media_kind, caption=text)


def verify_store(label: str, directory: Path, sdk_binary: Path | None, *,
                 media_kind: str | None = None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / ("state.json" if label == "json" else "state.sqlite3"))}
    if media_kind is not None:
        options["attachment_dir"] = str(directory / "blobs")
    app, registrations, identities = fixture(options)
    sdk_runs = []
    def sdk(endpoint, scenario, name):
        if sdk_binary is None:
            return
        path = directory/(name+".json")
        path.write_text(json.dumps(scenario), encoding="utf-8")
        result = subprocess.run([str(sdk_binary.resolve()), str(endpoint[1]), str(path)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
        (directory/(name+".log")).write_text(result.stdout+result.stderr, encoding="utf-8")
        assert result.returncode == 0, (name, result.stderr)
        sdk_runs.append(name)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        old_message = read_target(bob, "Before connection", media_kind)
        connect(owner, identities["studio"], permissions=7)
        connection = connections(bot)["connections"][0]
        target = read_target(bob, "Actual incoming read target", media_kind)
        request = intent(connection, target["message_id"])
        assert get(owner)["execution_permissions"] == 7
        if media_kind is not None:
            from server.server.business_bot_runtime import prune_bot_runtime
            features = app.state.account_features["u_alice"]
            runtime = features["business_bot_runtime"]
            field = media_kind + "_access"
            consent = runtime[field]
            assert consent is True
            for missing in (False, True):
                if missing:
                    runtime.pop(field)
                else:
                    runtime[field] = False
                before = read_state(app)
                current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
                same = payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                    {"revision": current["revision"], "configuration": current["configuration"]}))
                assert same == current and read_state(app) == before
                error(bot.request(READ, request), "conversation_permission_denied")
                copied = deepcopy(features)
                prune_bot_runtime(copied, "unrelated", bot_id=identities["studio"],
                    revision=connection["configuration_revision"])
                assert copied["business_bot_runtime"].get(field, False) is False
                assert read_state(app) == before
                runtime[field] = consent
            for blocker, blocked in ((owner, "u_bob"), (bob, "u_alice")):
                payload(blocker.request(MessageType.BLOCK_USER_REQUEST,
                    {"target_user_id": blocked}), "block_user_ack")
                before = read_state(app)
                error(bot.request(READ, request), "conversation_permission_denied")
                assert read_state(app) == before
                payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST,
                    {"target_user_id": blocked}), "block_user_ack")
            before = read_state(app)
            with patch.object(app.chat_service, "hidden_message_ids", return_value={target["message_id"]}):
                error(bot.request(READ, request), "conversation_permission_denied")
            assert read_state(app) == before
        before = read_state(app)
        target_row = next(m for m in app.state.conversations[CHAT].messages
                          if m["message_id"] == target["message_id"])
        for field, value in (("deleted", True), ("scheduled", True), ("attachment_id", "owned-media"),
                             ("business_bot", {"id": identities["studio"], "name": "Studio", "username": "studio"})):
            previous = deepcopy(target_row)
            target_row[field] = value
            error(bot.request(READ, request), "conversation_permission_denied")
            target_row.clear()
            target_row.update(previous)
        assert read_state(app) == before
        denied = {"expected_error": "conversation_permission_denied"}
        for actor in (owner, bob):
            error(actor.request(READ, request), "conversation_permission_denied")
        error(bot.request(MessageType.MESSAGE_READ, {"conversation_id": CHAT,
            "message_id": target["message_id"]}), "conversation_access_denied")
        for extra in ({"owner_user_id": "u_bob"}, {"connection_id": "business:u_alice:0"},
                      {"message_id": old_message["message_id"]}, {"message_id": "unknown"}):
            error(bot.request(READ, {**request, **extra}), "conversation_permission_denied")
        for extra in ({"owner_user_id": []}, {"message_id": {}}, {"pause_revision": True},
                      {"pause_revision": -1}, {"conversation_id": ""}, {"extra": True}):
            assert bot.request(READ, {**request, **extra})["type"] == "error"
        assert read_state(app) == before
        outgoing = read_target(owner, "Owner outgoing is not a read target", media_kind)
        error(bot.request(READ, intent(connection, outgoing["message_id"])), "conversation_permission_denied")
        payload(owner.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST,
            {"conversation_id": CHAT, "unread_mark": True}), "conversation_unread_mark_update_response")
        before = read_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned read persistence failure")):
            error(bot.request(READ, request), "unknown")
        assert read_state(app) == before
        result = payload(bot.request(READ, request), RESPONSE)
        assert result["changed"] and result["last_read_message_id"] == target["message_id"]
        assert set(result) == {"bot_user_id", "owner_user_id", "owner_name", "connection_id",
            "configuration_revision", "pause_revision", "execution_permissions", "conversation_id",
            "peer_user_id", "message_id", "last_read_message_id", "changed"}
        assert "u_alice" not in app.state.conversation_unread_marks
        assert identities["studio"] not in app.state.conversations[CHAT].participant_user_ids
        assert app.state.conversations[CHAT].messages[-2]["private_read_at_ms"] > 0
        owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})
        bob.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})
        for peer in (owner, bob):
            pushes = [p for p in peer.pending if p["type"] == "message_read_update"
                      and p["payload"]["last_read_message_id"] == target["message_id"]]
            assert pushes and pushes[-1]["payload"]["reader_user_id"] == "u_alice"
            assert pushes[-1]["unread_state"]["user_id"] == peer.actor
        assert all("preferences_state" not in p and "unread_state" not in p for p in bot.pending)
        before = read_state(app)
        assert not payload(bot.request(READ, request), RESPONSE)["changed"]
        assert read_state(app) == before
        later = read_target(bob, "Later incoming for race and lost ACK", media_kind)
        race_request = intent(connection, later["message_id"])
        results, failures = [], []
        barrier = threading.Barrier(2)
        def contender():
            try:
                with Peer(endpoint) as device:
                    device.login("studio")
                    barrier.wait(5)
                    results.append(payload(device.request(READ, race_request), RESPONSE))
            except BaseException as exc:
                failures.append(repr(exc))
        workers = [threading.Thread(target=contender) for _ in range(2)]
        for worker in workers:
            worker.start()
        for worker in workers:
            worker.join(10)
        assert not failures and len(results) == 2 and sum(r["changed"] for r in results) == 1
        assert not payload(bot.request(READ, request), RESPONSE)["changed"]
        assert app.state.conversations[CHAT].read_markers["u_alice"] == later["message_id"]
        sdk(endpoint, {"mode": "mark-read", **request, "expected_changed": 0,
            "expected_last_read_message_id": later["message_id"]}, "sdk-monotonic-replay")
        sdk(endpoint, {"mode": "local", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"]}, "sdk-local-invalid")
        sdk(endpoint, {"mode": "mark-read", **request, "message_id": old_message["message_id"],
            **denied}, "sdk-preconnection-denied")
        paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        error(bot.request(READ, request), "business_bots_conflict")
        error(bot.request(READ, {**request, "pause_revision": paused["pause_revision"]}), "conversation_permission_denied")
        resumed = payload(update(owner, paused, "resume"), "business_bot_chat_response")
        connection["pause_revision"] = resumed["pause_revision"]
        request = intent(connection, target["message_id"])
        features = app.state.account_features["u_alice"]
        features["premium"] = False
        error(bot.request(READ, request), "conversation_permission_denied")
        features["premium"] = True
        now = app.chat_service._now_ms()
        with patch.object(app.chat_service, "_now_ms", return_value=now+86400_001):
            assert get(owner)["execution_permissions"] == 1
            error(bot.request(READ, request), "conversation_permission_denied")
        # Active means either direction: an old incoming target is readable after a fresh outgoing.
        messages = app.state.conversations[CHAT].messages
        stamps = [m.get("created_at_ms", 0) for m in messages]
        for m in messages:
            m["created_at_ms"] = now-86400_001
        fresh = payload(owner.request(MessageType.MESSAGE_SEND,
            {"conversation_id": CHAT, "text": "Fresh owner activity"}), "message_deliver")
        assert get(owner)["execution_permissions"] == 5
        assert not payload(bot.request(READ, request), RESPONSE)["changed"]
        for m, stamp in zip(messages, stamps):
            m["created_at_ms"] = stamp
        # A persisted old six-field runtime must not activate a newly supported requested bit.
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        runtime.pop("activation_permissions")
        runtime.pop("deletions", None)
        app.state.save_runtime_state()
        before = deepcopy(app.state.account_features)
        current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        assert current["execution_permissions"] == 3 and current["pending_execution_permissions"] == 4
        assert app.state.account_features == before
        same = payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
            {"revision": current["revision"], "configuration": current["configuration"]}))
        assert same == current and app.state.account_features == before
        error(bot.request(READ, request), "conversation_permission_denied")
        removed = payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 3
        assert app.business_bots.get("u_alice")["pending_execution_permissions"] == 4
        # A genuine owner change restores selected recipients and creates a new ceiling7 incarnation.
        connect(owner, identities["studio"], permissions=7)
        current_connection = connections(bot)["connections"][0]
        error(bot.request(READ, request), "conversation_permission_denied")
        final = read_target(bob, "Post-upgrade durable target", media_kind)
        final_request = intent(current_connection, final["message_id"])
        sdk(endpoint, {"mode": "mark-read", **final_request, "expected_changed": 1,
            "expected_last_read_message_id": final["message_id"]}, "sdk-fresh-read")
        if sdk_binary is None:
            assert payload(bot.request(READ, final_request), RESPONSE)["changed"]
        assert not payload(bot.request(READ, final_request), RESPONSE)["changed"]
        if sdk_binary is not None:
            original = app.dispatch
            mutations = [
                lambda r: r.__setitem__("type", "business_bot_reply_response"),
                lambda r: r.__setitem__("session_id", "wrong-owned-session"),
                lambda r: r["payload"].__setitem__("bot_user_id", "u_bob"),
                lambda r: r["payload"].__setitem__("owner_user_id", "u_bob"),
                lambda r: r["payload"].__setitem__("connection_id", "business:u_alice:0"),
                lambda r: r["payload"].__setitem__("pause_revision", True),
                lambda r: r["payload"].__setitem__("execution_permissions", 8),
                lambda r: r["payload"].__setitem__("execution_permissions", 3),
                lambda r: r["payload"].__setitem__("message_id", "wrong-target"),
                lambda r: r["payload"].__setitem__("last_read_message_id", ""),
                lambda r: r["payload"].__setitem__("peer_user_id", "u_alice"),
                lambda r: r["payload"].__setitem__("changed", 1),
            ]
            for index, mutation in enumerate(mutations):
                witnessed = []
                def malformed(message, **kwargs):
                    response = original(message, **kwargs)
                    if response.get("type") == RESPONSE:
                        response = deepcopy(response)
                        mutation(response)
                        witnessed.append(message["type"])
                    return response
                before = read_state(app)
                with patch.object(app, "dispatch", side_effect=malformed):
                    sdk(endpoint, {"mode": "mark-read", **final_request,
                        "expected_error": "bad_response"}, f"sdk-malformed-{index:02d}")
                assert witnessed == [READ.value] and read_state(app) == before
            sdk(endpoint, {"mode": "mark-read", **final_request, "expected_changed": 0,
                "expected_last_read_message_id": final["message_id"]}, "sdk-final-healthy")
        assert get(owner)["execution_permissions"] == 7
        final_id = final["message_id"]
    restarted = None
    if label != "memory":
        context = multiprocessing.get_context("spawn")
        ready, release = context.Queue(), context.Event()
        process = context.Process(target=child, args=(options, registrations, final_id, final_id, ready, release))
        process.start()
        try:
            restarted = ready.get(timeout=20)
            assert restarted["pid"] == process.pid != os.getpid()
        finally:
            release.set()
            process.join(10)
            assert not process.is_alive() and process.exitcode == 0
    return {"store": label, "media_kind": media_kind, "actual_tcp": True, "canonical_rollback": True,
        "current_policy_monotonic_race": True, "private_owner_peer_push": True,
        "legacy_no_silent_activation": True, "distinct_process_restart": restarted, "sdk_runs": sdk_runs}


def verify_lost_ack(directory: Path, *, media_kind: str | None = None) -> dict:
    options = {}
    if media_kind is not None:
        directory.mkdir()
        options["attachment_dir"] = str(directory / "blobs")
    app, _, identities = fixture(options)
    dropped = []
    def configure(server):
        dropped.append(drop_first_reply(server, lambda r: r.get("type") == RESPONSE, "message_id"))
    with local_server(app, configure) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob:
        owner.login("alice")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=7)
        target = read_target(bob, "Actual lost read acknowledgement", media_kind)
        with Peer(endpoint) as bot:
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            request = intent(connection, target["message_id"])
            bot.socket.settimeout(.4)
            try:
                bot.request(READ, request)
            except TimeoutError:
                pass
            else:
                raise AssertionError("Actual Bot read reply was not dropped")
        assert dropped[0] == [target["message_id"]]
        before = read_state(app)
        with Peer(endpoint) as bot:
            bot.login("studio")
            replay = payload(bot.request(READ, request), RESPONSE)
            assert not replay["changed"] and replay["last_read_message_id"] == target["message_id"]
        assert read_state(app) == before
    return {"actual_dropped_frame": dropped[0], "retry_no_second_mutation": True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(verify_store(label, args.evidence_dir/label, args.sdk_binary))
        print("[ok] actual Bot mark-read", label, flush=True)
    proof["lost_ack"] = verify_lost_ack(args.evidence_dir)
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir/"proof.json").write_text(json.dumps(proof, indent=2)+"\n", encoding="utf-8")


if __name__ == "__main__":
    main()
