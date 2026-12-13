"""Validator for account export + delete (M95).

Drives an in-process ServerApplication through register → operate → export
→ delete and asserts:

  1. Export contains profile + devices + sessions + contacts + push tokens
     + authored messages with correct shape.
  2. Delete with wrong password -> ACCOUNT_DELETE_AUTH_FAILED, account intact.
  3. Delete with correct password tombstones authored messages, removes
     sessions / devices / push tokens / contacts (both directions).
  4. Other users still see the conversation but the deleted user's
     messages now show sender=u_deleted, deleted=true.
  5. After delete, login with the same username fails (UNKNOWN_USER /
     INVALID_CREDENTIALS) — same code path.
  6. 2FA-protected accounts require fresh TOTP code on delete.
"""
from __future__ import annotations

import base64
import json
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Event
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from server.server.services.two_fa import generate_totp_code  # noqa: E402
from server.server.state import ConversationRecord  # noqa: E402
from scripts.validate_connection_resume import Peer, local_server  # noqa: E402


def _login(app, user, password, device, seq, two_fa_code: str = ""):
    return app.dispatch({
        **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"corr_login_{seq}", sequence=seq),
        "payload": {
            "username": user, "password": password, "device_id": device,
            "two_fa_code": two_fa_code,
        },
    })


def _send(app, sess, conv, text, seq):
    return app.dispatch({
        **make_envelope(MessageType.MESSAGE_SEND, correlation_id=f"corr_send_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"conversation_id": conv, "text": text},
    })


def _add_contact(app, sess, target, seq):
    return app.dispatch({
        **make_envelope(MessageType.CONTACT_ADD, correlation_id=f"corr_ca_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"target_user_id": target},
    })


def _push_register(app, sess, platform, token, seq):
    return app.dispatch({
        **make_envelope(MessageType.PUSH_TOKEN_REGISTER, correlation_id=f"corr_pr_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"platform": platform, "token": token},
    })


def _export(app, sess, seq):
    return app.dispatch({
        **make_envelope(MessageType.ACCOUNT_EXPORT_REQUEST, correlation_id=f"corr_exp_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {},
    })


def _delete(app, sess, password, two_fa_code, seq):
    return app.dispatch({
        **make_envelope(MessageType.ACCOUNT_DELETE_REQUEST, correlation_id=f"corr_del_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"password": password, "two_fa_code": two_fa_code},
    })


def scenario_export_returns_full_snapshot():
    print("[scenario] export returns profile + devices + sessions + contacts + push tokens + authored messages")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice", 1)["payload"]
    _send(app, alice, "conv_alice_bob", "hello world", 2)
    _send(app, alice, "conv_alice_bob", "second message", 3)
    _add_contact(app, alice, "u_bob", 4)
    _push_register(app, alice, "fcm", "fcm_token_alice", 5)
    resp = _export(app, alice, 6)
    assert resp["type"] == "account_export_response", resp
    body = resp["payload"]
    assert body["user_id"] == "u_alice"
    assert body["profile"]["username"] == "alice"
    # at least one device, one session
    assert any(d["device_id"] == "dev_alice" for d in body["devices"])
    assert any(s["device_id"] == "dev_alice" for s in body["sessions"])
    # contacts captured
    assert any(c["target_user_id"] == "u_bob" for c in body["contacts"])
    # push tokens captured
    assert any(t["platform"] == "fcm" and t["device_id"] == "dev_alice" for t in body["push_tokens"])
    encoded = json.dumps(body)
    assert "fcm_token_alice" not in encoded and alice["session_id"] not in encoded
    assert "two_fa_secret" not in body["profile"] and "password_hash" not in body["profile"]
    # authored messages: at least the two we sent (plus whatever was in seed)
    sent_texts = {m["text"] for m in body["authored_messages"] if m["text"]}
    assert "hello world" in sent_texts and "second message" in sent_texts
    print("[ok ] export populates every expected section")


def scenario_archive_index_respects_selection_and_membership():
    print("[scenario] archive index pages through only visible chats and requested account data")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "archive-alice", 1)["payload"]
    bob = _login(app, "bob", "bob_pw", "archive-bob", 2)["payload"]
    _add_contact(app, alice, "u_bob", 3)
    _push_register(app, alice, "fcm", "archive-test-push-token", 4)
    _send(app, alice, "conv_alice_bob", "Private conversation before clearing", 5)
    app.chat_service.update_conversation_history("conv_alice_bob", "u_alice", True, False)
    for sequence in range(51):
        identifier = f"index_archive_{sequence:02d}"
        app.state.conversations[identifier] = ConversationRecord(
            identifier, ["u_alice"], title=f"Archive {sequence}", peer_kind="channel")
    app.state.conversations["archive_bob_only"] = ConversationRecord(
        "archive_bob_only", ["u_bob"], title="Bob's private group", peer_kind="group")

    def index(session, sequence, params):
        return app.dispatch({
            **make_envelope(MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST, correlation_id=f"corr_archive_{sequence}",
                            session_id=session["session_id"], actor_user_id=session["user_id"], sequence=sequence),
            "payload": params,
        })

    first = index(alice, 6, {"sections": ["contacts", "sessions", "other"]})["payload"]
    assert first["user_id"] == "u_alice" and len(first["chats"]) == 50
    assert first["next_after_chat_id"] == "index_archive_49"
    meta = json.loads(first["metadata_json"])
    assert set(meta) == {
        "exported_at_ms", "contacts", "devices", "sessions", "push_tokens", "call_history",
        "saved_gifs", "sticker_library", "conferences",
    }
    assert meta["saved_gifs"] == [] and meta["sticker_library"]["assets"] == []
    assert meta["contacts"] == [{"target_user_id": "u_bob"}]
    assert "archive-test-push-token" not in first["metadata_json"] and alice["session_id"] not in first["metadata_json"]
    second = index(alice, 7, {"after_chat_id": first["next_after_chat_id"]})["payload"]
    assert [row["id"] for row in second["chats"]] == ["index_archive_50"]
    assert not second["next_after_chat_id"] and json.loads(second["metadata_json"]) == {}
    foreign = index(bob, 8, {})["payload"]
    assert {row["id"] for row in foreign["chats"]} == {"archive_bob_only", "conv_alice_bob"}
    profile = index(alice, 9, {"include_chats": False, "sections": ["profile"]})["payload"]
    assert not profile["chats"] and "avatar_attachment_id" not in json.loads(profile["metadata_json"])["profile"]
    invalid = index(alice, 10, {"sections": {"profile": True}})
    assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload"
    assert all(row["text"] != "Private conversation before clearing"
               for row in _export(app, alice, 11)["payload"]["authored_messages"])
    print("[ok ] stable page cursor, hidden chats, account separation and credential-free sections")


def scenario_delete_with_wrong_password_keeps_account():
    print("[scenario] delete with wrong password -> ACCOUNT_DELETE_AUTH_FAILED, account intact")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice", 1)["payload"]
    resp = _delete(app, alice, "WRONG", "", 2)
    assert resp["type"] == "error", resp
    assert resp["payload"]["code"] == "account_delete_auth_failed", resp
    # account + session still exist
    assert "u_alice" in app.state.users
    assert alice["session_id"] in app.state.sessions
    print("[ok ] wrong password rejected; user record intact")


def scenario_delete_tombstones_messages():
    print("[scenario] delete tombstones authored messages + removes session/device/contacts")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice", 1)["payload"]
    bob = _login(app, "bob", "bob_pw", "dev_bob", 2)["payload"]
    _send(app, alice, "conv_alice_bob", "before delete", 3)
    _add_contact(app, alice, "u_bob", 4)
    _add_contact(app, bob, "u_alice", 5)  # bob has alice as a contact too
    _push_register(app, alice, "fcm", "fcm_token_alice", 6)
    # snapshot pre-delete
    pre_msg_count = sum(1 for m in app.state.conversations["conv_alice_bob"].messages
                        if m.get("sender_user_id") == "u_alice")
    assert pre_msg_count >= 1
    # do the delete
    resp = _delete(app, alice, "alice_pw", "", 7)
    assert resp["type"] == "account_delete_response", resp
    summary = resp["payload"]
    assert summary["user_id"] == "u_alice"
    assert summary["messages_tombstoned"] == pre_msg_count
    assert summary["sessions_revoked"] >= 1
    assert summary["devices_removed"] >= 1
    assert summary["push_tokens_removed"] >= 1
    assert summary["contacts_removed"] >= 1  # both directions
    # alice gone
    assert "u_alice" not in app.state.users
    assert alice["session_id"] not in app.state.sessions
    # alice's messages tombstoned
    conv = app.state.conversations["conv_alice_bob"]
    for msg in conv.messages:
        if msg.get("text") == "before delete":
            assert msg["sender_user_id"] == "u_deleted"
            assert msg.get("deleted") is True
            break
    # bob's contact list shouldn't reference alice anymore
    assert "u_alice" not in app.state.contacts.get("u_bob", [])
    # bob's session intact
    assert bob["session_id"] in app.state.sessions
    print("[ok ] tombstone + cleanup all sides")


def scenario_login_after_delete_fails():
    print("[scenario] post-delete login with same username -> INVALID_CREDENTIALS")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice", 1)["payload"]
    _delete(app, alice, "alice_pw", "", 2)
    relogin = _login(app, "alice", "alice_pw", "dev_alice_2", 3)
    assert relogin["type"] == "error", relogin
    assert relogin["payload"]["code"] == "invalid_credentials", relogin
    print("[ok ] deleted username can't log back in")


def scenario_delete_with_2fa_requires_totp():
    print("[scenario] 2FA-protected account: delete needs valid two_fa_code")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice", 1)["payload"]
    # Enable 2FA
    enr = app.dispatch({
        **make_envelope(MessageType.TWO_FA_ENABLE_REQUEST, correlation_id="corr_2fa_e",
                        session_id=alice["session_id"], actor_user_id=alice["user_id"], sequence=2),
        "payload": {},
    })
    secret = enr["payload"]["secret"]
    app.dispatch({
        **make_envelope(MessageType.TWO_FA_VERIFY_REQUEST, correlation_id="corr_2fa_v",
                        session_id=alice["session_id"], actor_user_id=alice["user_id"], sequence=3),
        "payload": {"code": generate_totp_code(secret)},
    })
    # Delete WITHOUT a code -> rejected
    resp = _delete(app, alice, "alice_pw", "", 4)
    assert resp["type"] == "error", resp
    assert resp["payload"]["code"] == "account_delete_auth_failed", resp
    # Delete WITH the right code -> succeeds
    resp = _delete(app, alice, "alice_pw", generate_totp_code(secret), 5)
    assert resp["type"] == "account_delete_response", resp
    print("[ok ] 2FA-protected delete requires fresh TOTP")


def check_delete_write_failure(**storage):
    now = 1_800_000_000
    app = ServerApplication(**storage, clock=lambda: now)
    delete = MessageType.ACCOUNT_DELETE_REQUEST
    send = MessageType.MESSAGE_SEND
    peer = "conv_alice_bob"
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(send, {"conversation_id": peer, "text": "before failed deletion"})["type"] == "message_deliver"
        assert bob.request(MessageType.CONTACT_ADD, {"target_user_id": "u_alice"})["type"] == "contact_list_response"
        before = deepcopy(app.state._runtime_payload())
        persisted = ServerApplication(**storage).state._runtime_payload()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            denied = alice.request(delete, {"password": "alice_pw"})
        assert denied["type"] == "error" and denied["payload"]["code"] == "unknown"
        assert app.state._runtime_payload() == before
        assert ServerApplication(**storage).state._runtime_payload() == persisted

        saving, resume, other_save = Event(), Event(), Event()
        save = app.state.save_runtime_state

        def fail_deletion():
            if saving.is_set():
                other_save.set()
                return save()
            saving.set()
            assert resume.wait(5), "Test did not release the paused account deletion"
            raise OSError("fixture write failed")

        with patch.object(app.state, "save_runtime_state", side_effect=fail_deletion), ThreadPoolExecutor(2) as workers:
            deleting = workers.submit(alice.request, delete, {"password": "alice_pw"})
            try:
                assert saving.wait(5)
                sending = workers.submit(bob.request, send, {"conversation_id": peer, "text": "saved alongside retry"})
                assert not other_save.wait(0.3), "Another writer entered the account deletion transaction"
            finally:
                resume.set()
            assert deleting.result(5)["type"] == "error"
            assert sending.result(5)["type"] == "message_deliver"

        before_delete = bob.request(MessageType.CONVERSATION_SYNC, {})["payload"]["conversations"]
        previous = next(conversation for conversation in before_delete if conversation["conversation_id"] == peer)
        accepted = alice.request(delete, {"password": "alice_pw"})
        assert accepted["type"] == "account_delete_response", accepted["type"]
        sync = bob.request(MessageType.CONVERSATION_SYNC, {
            "cursors": {peer: previous["messages"][-1]["message_id"]},
            "versions": {peer: previous["version"]},
        })["payload"]
        changed, = [row for row in sync["conversations"] if row["conversation_id"] == peer]
        assert changed["full_snapshot"] and changed["version"] > previous["version"]
        assert any(message.get("deleted") and message["sender_user_id"] == "u_deleted" for message in changed["messages"])
        assert changed["title"] == "Deleted Account" and set(changed["participant_user_ids"]) == {"u_bob", "u_deleted"}
        denied = bob.request(send, {"conversation_id": peer, "text": "cannot send to a deleted account"})
        assert denied["type"] == "error" and denied["payload"]["code"] == "unknown_user"
        restored = ServerApplication(**storage)
        assert "u_alice" not in restored.state.users and "u_bob" in restored.state.users
        saved = restored.state.conversations[peer].messages
        assert any(message["text"] == "saved alongside retry" for message in saved)
        assert any(message.get("deleted") and message["sender_user_id"] == "u_deleted" for message in saved)


def scenario_delete_failure_then_retry():
    with TemporaryDirectory(prefix="account-deletion-") as directory:
        check_delete_write_failure(db_file=str(Path(directory) / "accounts.sqlite"))
        check_delete_write_failure(state_file=str(Path(directory) / "accounts.json"))
    print("[ok ] failed deletion preserves live and stored accounts, serializes writes, and permits retry")


def check_deleted_account_media(**storage):
    app = ServerApplication(**storage)
    peer = "conv_alice_bob"
    content = base64.b64encode(b"account media fixture").decode("ascii")
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        secondary = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "observed-deletion",
        })
        assert secondary["type"] == "login_response"
        observer.credential, observer.actor = secondary["payload"]["session_id"], "u_alice"

        attachments = []
        for filename in ("forwarded.bin", "orphaned.bin"):
            reply = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
                "conversation_id": peer, "caption": filename, "filename": filename,
                "mime_type": "application/octet-stream", "size_bytes": len(b"account media fixture"),
                "content_b64": content,
            })
            assert reply["type"] == "message_deliver", reply["type"]
            attachments.append(reply["payload"])
        forwarded, orphaned = attachments
        kept_key = app.state.attachments[forwarded["attachment_id"]].storage_key
        orphaned_key = app.state.attachments[orphaned["attachment_id"]].storage_key
        forwarded_message = bob.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": peer, "source_message_id": forwarded["message_id"],
            "target_conversation_id": peer,
        })
        assert forwarded_message["type"] == "message_deliver"
        assert forwarded_message["payload"]["attachment_id"] == forwarded["attachment_id"]
        forwarded_back = alice.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": peer, "source_message_id": forwarded_message["payload"]["message_id"],
            "target_conversation_id": peer,
        })
        assert forwarded_back["type"] == "message_deliver"
        poll = alice.request(MessageType.POLL_CREATE_REQUEST, {
            "conversation_id": peer, "question": "Private lunch poll", "options": ["Soup", "Salad"],
        })
        assert poll["type"] == "poll_updated"
        due = int(time.time() * 1000) + 60_000
        scheduled = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": peer, "text": "Private scheduled draft", "scheduled_at_ms": due,
        })
        assert scheduled["type"] == "message_deliver" and scheduled["payload"]["scheduled"]
        draft_id = scheduled["payload"]["message_id"]
        tombstone_ids = {forwarded_back["payload"]["message_id"], poll["payload"]["message_id"]}
        remote = alice.request(MessageType.REMOTE_INVITE, {
            "requester_device_id": "connection-fixture-alice", "target_device_id": "connection-fixture-bob",
        })
        assert remote["type"] == "remote_session_state", remote["type"]
        remote_id = remote["payload"]["remote_session_id"]
        assert remote_id in app.state.remote_sessions

        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            denied = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert denied["type"] == "error" and remote_id in app.state.remote_sessions
        blobs = Path(storage["attachment_dir"])
        assert (blobs / kept_key).is_file() and (blobs / orphaned_key).is_file()
        accepted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert accepted["type"] == "account_delete_response", accepted["type"]
        assert observer.request(MessageType.CONVERSATION_SYNC, {})["payload"]["code"] == "invalid_session"
        ended, = [event for event in observer.pending if event["type"] == "session_ended"]
        assert ended["session_id"] == observer.credential and ended["actor_user_id"] == "u_alice"
        assert ended["payload"] == {"reason": "account_deleted"}
        assert remote_id not in app.state.remote_sessions
        assert (blobs / kept_key).is_file() and not (blobs / orphaned_key).exists()
        denied = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": orphaned["attachment_id"]})
        assert denied["type"] == "error" and denied["payload"]["code"] == "unknown_attachment"
        assert not any(event["type"] == "session_ended" for event in bob.pending)
        history, = [event for event in bob.pending if event["type"] == "conversation_history_updated"]
        assert history["actor_user_id"] == bob.actor and history["session_id"] == bob.credential
        snapshot = history["payload"]["conversation"]
        assert snapshot["conversation_id"] == peer and snapshot["full_snapshot"] and snapshot["title"] == "Deleted Account"
        received = {row["message_id"]: row for row in snapshot["messages"]}
        assert draft_id not in received
        assert all(received[mid]["deleted"] and not received[mid]["text"] for mid in tombstone_ids)
        assert not app.chat_service.release_due_scheduled(now_ms=due + 1)

    restored = ServerApplication(**storage)
    assert remote_id not in restored.state.remote_sessions and "u_alice" not in restored.state.users
    messages = {item["message_id"]: item for item in restored.state.conversations[peer].messages}
    assert draft_id not in messages, "The deleted account's unpublished draft remained stored"
    for message_id in tombstone_ids:
        expected = {"message_id", "sender_user_id", "created_at_ms", "text", "deleted"}
        assert messages[message_id].keys() == expected, messages[message_id]
    with local_server(restored) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        kept = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": forwarded["attachment_id"]})
        assert kept["type"] == "attachment_fetch_response"
        assert kept["payload"]["content_b64"] == content and not kept["payload"]["uploader_user_id"]


def scenario_delete_media_and_remote_sessions():
    with TemporaryDirectory(prefix="account-media-deletion-") as directory:
        root = Path(directory)
        check_deleted_account_media(db_file=str(root / "accounts.sqlite"), attachment_dir=str(root / "sqlite-blobs"))
        check_deleted_account_media(state_file=str(root / "accounts.json"), attachment_dir=str(root / "json-blobs"))
    print("[ok ] deleted accounts release unreferenced media and remote sessions across restart")


def check_inactivity_preference(**storage):
    app = ServerApplication(**storage)
    app.state.account_settings["u_alice"] = {"message_preview_enabled": False}
    request = MessageType.ACCOUNT_INACTIVITY_REQUEST
    default = {"days": 365, "revision": 1, "configured": False, "expiration_enforced": False}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        assert alice.request(request, {})["type"] == "error"
        alice.login("alice")
        bob.login("bob")
        initial = alice.request(request, {})["payload"]
        scope = initial["account_scope"]
        assert len(scope) == 64 and scope != alice.credential
        assert initial == {**default, "user_id": alice.actor, "account_scope": scope}
        assert "account_inactivity" not in app.state.account_settings["u_alice"]
        assert alice.request(request, {}, actor=bob.actor)["payload"]["code"] == "session_actor_mismatch"
        for malformed in ({"days": 90}, {"days": True, "revision": 1}, {"days": 86400, "revision": 1},
                          {"days": 90, "revision": 0}, {"days": 90, "revision": 1, "user_id": bob.actor}):
            assert alice.request(request, malformed)["payload"]["code"] == "invalid_input_payload"
        bob_policy = bob.request(request, {})["payload"]
        assert bob_policy == {**default, "user_id": bob.actor, "account_scope": bob_policy["account_scope"]}
        assert bob_policy["account_scope"] != scope
        assert alice.request(request, {"days": 90, "revision": 1,
                                       "scope": bob_policy["account_scope"]})["payload"]["code"] == "account_inactivity_conflict"
        updated = alice.request(request, {"days": 90, "revision": 1, "scope": scope})["payload"]
        assert updated == {**initial, "days": 90, "revision": 2,
                           "configured": True, "expiration_enforced": True}
        assert alice.request(request, {"days": 90, "revision": 2})["payload"] == updated
        assert alice.request(request, {"days": 180, "revision": 1})["payload"]["code"] == "account_inactivity_conflict"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            assert alice.request(request, {"days": 180, "revision": 2})["type"] == "error"
        assert alice.request(request, {})["payload"] == updated
        assert bob.request(request, {})["payload"] == bob_policy
        assert app.state.account_settings["u_alice"]["message_preview_enabled"] is False

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        restored_policy = alice.request(request, {})["payload"]
        assert restored_policy["account_scope"] != scope
        assert restored_policy == {**updated, "account_scope": restored_policy["account_scope"]}
        retried = alice.request(request, {"days": 180, "revision": 2})["payload"]
        assert retried == {**restored_policy, "days": 180, "revision": 3}


def scenario_inactivity_preference():
    with TemporaryDirectory(prefix="account-inactivity-") as directory:
        root = Path(directory)
        check_inactivity_preference(db_file=str(root / "accounts.sqlite"))
        check_inactivity_preference(state_file=str(root / "accounts.json"))
    print("[ok ] account inactivity preferences validate actor, scope and revision and survive JSON/SQLite reload")


def check_inactivity_snapshot(storage: dict[str, str], operation: str) -> None:
    now = 1_800_000_000

    def clock() -> float:
        return now

    app = ServerApplication(clock=clock, **storage)
    if operation != "first-set":
        app.state.account_settings["u_alice"] = {"message_preview_enabled": False}
    staged = Event()
    release = Event()
    snapshot_started = Event()
    snapshot_finished = Event()
    original_save = app.state.save_runtime_state
    policy = MessageType.ACCOUNT_INACTIVITY_REQUEST
    marker = "Independent committed inactivity snapshot"

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        if operation != "first-set":
            assert alice.request(policy, {"days": 90, "revision": 1})["type"] == "account_inactivity_response"
        initial = alice.request(policy, {})["payload"]
        before = deepcopy(app.state.account_settings.get(alice.actor))
        foreign_before = deepcopy(app.state.account_settings.get(bob.actor))
        if operation == "activity":
            now += 3600
        payload = {} if operation == "activity" else {"days": 30, "revision": initial["revision"]}

        def failed_save() -> None:
            assert app.state.account_settings.get(alice.actor) != before, "The policy write was not staged"
            staged.set()
            assert release.wait(5), "The failed inactivity transaction was not released"
            raise OSError("Owned inactivity persistence failure")

        def snapshot() -> None:
            snapshot_started.set()
            try:
                with app.state.persistence_guard():
                    app.state.users[bob.actor].bio = marker
                    original_save()
            finally:
                snapshot_finished.set()

        with (
            ThreadPoolExecutor(1, thread_name_prefix="inactivity-request") as requests,
            ThreadPoolExecutor(1, thread_name_prefix="inactivity-snapshot") as snapshots,
            patch.object(app.state, "save_runtime_state", side_effect=failed_save),
        ):
            failing = requests.submit(alice.request, policy, payload)
            saved = None
            try:
                assert staged.wait(5), "The actual inactivity API did not reach its staged save"
                saved = snapshots.submit(snapshot)
                assert snapshot_started.wait(5), "The independent snapshot did not start"
                snapshot_early = snapshot_finished.wait(.2)
            finally:
                release.set()
                failed = failing.result(timeout=8)
                if saved is not None:
                    saved.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"

        # Inspect durable data before another authenticated request can record activity.
        restored = ServerApplication(clock=clock, **storage)
        live = deepcopy(app.state.account_settings.get(alice.actor))
        durable = deepcopy(restored.state.account_settings.get(alice.actor))
        print("[inactivity snapshot] " + json.dumps({
            "operation": operation, "snapshot_early": snapshot_early,
            "before": before, "live": live, "durable": durable,
        }, sort_keys=True))
        assert live == before, "Failed inactivity write changed the live owner settings"
        assert durable == before, "Failed inactivity state survived an independent durable snapshot"
        assert not snapshot_early, "Independent snapshot bypassed the pending inactivity transaction"
        assert restored.state.users[bob.actor].bio == marker
        assert restored.state.account_settings.get(bob.actor) == foreign_before

    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        retried = alice.request(policy, payload)
        assert retried["type"] == "account_inactivity_response", "The actual inactivity retry failed"
        result = retried["payload"]
        assert result["days"] == (90 if operation == "activity" else 30)
        assert result["revision"] == initial["revision"] + (operation != "activity")
        assert result["configured"] and result["expiration_enforced"]
        committed = deepcopy(restored.state.account_settings[alice.actor])
        expected_activity = (now * 1000 // 3_600_000 + 1) * 3_600_000
        assert committed["account_inactivity"]["active_through_ms"] == expected_activity
        if operation != "first-set":
            assert committed["message_preview_enabled"] is False
        assert alice.request(policy, {"days": result["days"], "revision": result["revision"]})["payload"] == result
        assert bob.request(policy, {})["payload"]["configured"] is False
        assert restored.state.account_settings.get(bob.actor) == foreign_before
        reloaded = ServerApplication(clock=clock, **storage)
        assert reloaded.state.account_settings[alice.actor] == committed
        assert reloaded.state.users[bob.actor].bio == marker


def scenario_inactivity_snapshot() -> None:
    with TemporaryDirectory(prefix="account-inactivity-snapshot-") as directory:
        root = Path(directory)
        for operation in ("first-set", "replace", "activity"):
            check_inactivity_snapshot({"db_file": str(root / f"{operation}.sqlite")}, operation)
            check_inactivity_snapshot({"state_file": str(root / f"{operation}.json")}, operation)
    print("[ok ] six actual inactivity API failures isolate independent JSON/SQLite snapshots, reload and retry")


def check_inactivity_expiry(**storage):
    now = 1_800_000_000

    def clock():
        return now

    day_seconds = 86_400
    app = ServerApplication(clock=clock, **storage)
    policy = MessageType.ACCOUNT_INACTIVITY_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(policy, {"days": 30, "revision": 1})["payload"]["expiration_enforced"]
        assert bob.request(policy, {"days": 30, "revision": 1})["payload"]["expiration_enforced"]
        authored = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": "conv_alice_bob", "text": "Message before account expiry",
        })["payload"]["message_id"]
        now += 29 * day_seconds
        assert bob.request(policy, {})["payload"]["revision"] == 2

    restored = ServerApplication(clock=clock, **storage)
    alice_expiry = restored.state.account_settings["u_alice"]["account_inactivity"]["active_through_ms"]
    bob_activity = restored.state.account_settings["u_bob"]["account_inactivity"]["active_through_ms"]
    assert bob_activity > alice_expiry
    now = alice_expiry // 1000 + 30 * day_seconds
    with patch.object(restored.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
        restored.maintain()
    assert {"u_alice", "u_bob"} <= restored.state.users.keys()

    now += 60
    with local_server(restored):
        deadline = time.monotonic() + 5
        while "u_alice" in restored.state.users and time.monotonic() < deadline:
            time.sleep(0.025)
    assert "u_alice" not in restored.state.users and "u_bob" in restored.state.users
    assert not restored.state.sessions_for_user("u_alice")
    assert "u_alice" not in restored.state.account_settings
    message, = [item for item in restored.state.conversations["conv_alice_bob"].messages
                if item["message_id"] == authored]
    assert message["sender_user_id"] == "u_deleted" and message["deleted"]

    reloaded = ServerApplication(clock=clock, **storage)
    with local_server(reloaded) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        rejected = alice.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "retired-account-test",
        })
        assert rejected["type"] == "error"
        bob.login("bob")
        assert bob.request(policy, {})["payload"]["days"] == 30


def scenario_inactivity_expiry():
    with TemporaryDirectory(prefix="account-inactivity-expiry-") as directory:
        root = Path(directory)
        check_inactivity_expiry(db_file=str(root / "accounts.sqlite"))
        check_inactivity_expiry(state_file=str(root / "accounts.json"))
    print("[ok ] account expiry rolls back failed writes, protects recent activity and survives JSON/SQLite reload")


def main() -> int:
    scenarios = [
        scenario_export_returns_full_snapshot,
        scenario_archive_index_respects_selection_and_membership,
        scenario_delete_with_wrong_password_keeps_account,
        scenario_delete_tombstones_messages,
        scenario_login_after_delete_fails,
        scenario_delete_with_2fa_requires_totp,
        scenario_delete_failure_then_retry,
        scenario_delete_media_and_remote_sessions,
        scenario_inactivity_preference,
        scenario_inactivity_snapshot,
        scenario_inactivity_expiry,
    ]
    for s in scenarios:
        s()
    print(f"\nAll {len(scenarios)}/{len(scenarios)} scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
