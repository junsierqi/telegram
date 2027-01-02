"""Validator for server-side per-(user, conversation) drafts (M99).

Scenarios:
  1. save round-trips through list (draft text + reply_to + updated_at_ms).
  2. Blank text without a Reply target auto-clears the draft (cleared=true).
  3. clear() removes an existing draft (cleared=true), and is idempotent
     (cleared=false on the second call).
  4. Save against UNKNOWN_CONVERSATION returns the typed error and writes
     no state.
  5. Save against a conversation the user is NOT a participant of returns
     CONVERSATION_ACCESS_DENIED — drafts shouldn't leak existence.
  6. MESSAGE_SEND in a conversation auto-clears the draft (so the same
     message doesn't get "sent" twice if the client races a save+send).
  7. list_for_user only returns the actor's drafts, not someone else's.
"""
from __future__ import annotations

import argparse
import json
import sys
import threading
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_envelope
from server.server.state import DraftRecord


def _login(app, user, pw, dev, seq):
    resp = app.dispatch({
        **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"corr_l_{seq}", sequence=seq),
        "payload": {"username": user, "password": pw, "device_id": dev},
    })
    assert resp["type"] == "login_response", resp
    return resp["payload"]


def _save(app, sess, conv, text, seq, *, reply_to="", formatting=None):
    payload = {"conversation_id": conv, "text": text, "reply_to_message_id": reply_to}
    kind = MessageType.DRAFT_SAVE_REQUEST
    if formatting is not None:
        payload["formatting"] = formatting
        kind = MessageType.FORMATTED_DRAFT_SAVE_REQUEST
    return app.dispatch({
        **make_envelope(kind, correlation_id=f"corr_s_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": payload,
    })


def _list(app, sess, seq):
    return app.dispatch({
        **make_envelope(MessageType.DRAFT_LIST_REQUEST, correlation_id=f"corr_ls_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {},
    })


def _clear(app, sess, conv, seq):
    return app.dispatch({
        **make_envelope(MessageType.DRAFT_CLEAR_REQUEST, correlation_id=f"corr_c_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"conversation_id": conv},
    })


def _send(app, sess, conv, text, seq):
    return app.dispatch({
        **make_envelope(MessageType.MESSAGE_SEND, correlation_id=f"corr_msg_{seq}",
                        session_id=sess["session_id"], actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"conversation_id": conv, "text": text},
    })


def scenario_save_then_list():
    print("[scenario] save round-trips through list")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    resp = _save(app, alice, "conv_alice_bob", "hello, half-typed", 2, reply_to="msg_seed_1")
    assert resp["type"] == "draft_save_response", resp
    assert resp["payload"]["cleared"] is False
    drafted = resp["payload"]["draft"]
    assert drafted["conversation_id"] == "conv_alice_bob"
    assert drafted["text"] == "hello, half-typed"
    assert drafted["reply_to_message_id"] == "msg_seed_1"
    assert drafted["updated_at_ms"] > 0
    listed = _list(app, alice, 3)
    assert listed["type"] == "draft_list_response", listed
    drafts = listed["payload"]["drafts"]
    assert len(drafts) == 1 and drafts[0]["text"] == "hello, half-typed", drafts
    print("[ok ] save + list round-trip")


def scenario_empty_text_autoclears():
    print("[scenario] empty text auto-clears the draft")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    _save(app, alice, "conv_alice_bob", "wip", 2)
    resp = _save(app, alice, "conv_alice_bob", "   ", 3)
    assert resp["type"] == "draft_save_response", resp
    assert resp["payload"]["cleared"] is True
    assert resp["payload"]["draft"]["text"] == ""
    listed = _list(app, alice, 4)
    assert listed["payload"]["drafts"] == []
    print("[ok ] whitespace-only text cleared the draft")


def scenario_clear_idempotent():
    print("[scenario] clear() removes a draft and is idempotent")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    _save(app, alice, "conv_alice_bob", "wip", 2)
    r1 = _clear(app, alice, "conv_alice_bob", 3)
    assert r1["type"] == "draft_clear_response" and r1["payload"]["cleared"] is True
    r2 = _clear(app, alice, "conv_alice_bob", 4)
    assert r2["payload"]["cleared"] is False, r2
    print("[ok ] clear -> cleared=true; second clear -> cleared=false")


def scenario_save_unknown_conversation():
    print("[scenario] save against unknown conversation -> UNKNOWN_CONVERSATION")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    resp = _save(app, alice, "conv_does_not_exist", "wip", 2)
    assert resp["type"] == "error", resp
    assert resp["payload"]["code"] == "unknown_conversation", resp
    print("[ok ] unknown conversation rejected")


def scenario_save_non_participant():
    print("[scenario] save in a conversation user isn't part of -> CONVERSATION_ACCESS_DENIED")
    app = ServerApplication()
    # Register carol so alice has a conversation she's not a member of.
    reg = app.dispatch({
        **make_envelope(MessageType.REGISTER_REQUEST, correlation_id="corr_reg", sequence=1),
        "payload": {"username": "carol", "password": "carol_pw",
                    "display_name": "Carol", "device_id": "dev_c"},
    })
    assert reg["type"] == "register_response", reg
    carol = reg["payload"]
    alice = _login(app, "alice", "alice_pw", "dev_a", 2)
    # carol creates a 1:1 with bob (alice not included).
    create = app.dispatch({
        **make_envelope(MessageType.CONVERSATION_CREATE, correlation_id="corr_cc",
                        session_id=carol["session_id"], actor_user_id=carol["user_id"], sequence=3),
        "payload": {"participant_user_ids": ["u_bob"], "title": "carol+bob"},
    })
    assert create["type"] == "conversation_updated", create
    cb_id = create["payload"]["conversation_id"]
    resp = _save(app, alice, cb_id, "sneaky draft", 4)
    assert resp["type"] == "error", resp
    assert resp["payload"]["code"] == "conversation_access_denied", resp
    print("[ok ] non-participant draft save rejected")


def scenario_message_send_clears_draft():
    print("[scenario] sending a message auto-clears the per-conversation draft")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    _save(app, alice, "conv_alice_bob", "draft about to ship", 2)
    listed = _list(app, alice, 3)
    assert len(listed["payload"]["drafts"]) == 1
    resp = _send(app, alice, "conv_alice_bob", "actual sent text", 4)
    assert resp["type"] == "message_deliver", resp
    listed2 = _list(app, alice, 5)
    assert listed2["payload"]["drafts"] == [], listed2
    print("[ok ] MESSAGE_SEND wiped the draft")


def scenario_list_per_user_isolation():
    print("[scenario] list_for_user only returns the actor's drafts")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    bob = _login(app, "bob", "bob_pw", "dev_b", 2)
    _save(app, alice, "conv_alice_bob", "alice's draft", 3)
    _save(app, bob, "conv_alice_bob", "bob's draft", 4)
    a_list = _list(app, alice, 5)["payload"]["drafts"]
    b_list = _list(app, bob, 6)["payload"]["drafts"]
    assert len(a_list) == 1 and a_list[0]["text"] == "alice's draft", a_list
    assert len(b_list) == 1 and b_list[0]["text"] == "bob's draft", b_list
    print("[ok ] each user sees only their own drafts")


def check_formatted_draft(**storage):
    app = ServerApplication(**storage)
    alice = _login(app, "alice", "alice_pw", "rich_draft_desktop", 1)
    bob = _login(app, "bob", "bob_pw", "rich_draft_other", 2)
    cid = "conv_alice_bob"
    formatting = {"spans": [{"offset": 1, "length": 2, "tags": "**"}], "blocks": []}
    saved = _save(app, alice, cid, "A🙂B", 3, reply_to="msg_seed_1", formatting=formatting)["payload"]["draft"]
    assert saved["formatting"] == formatting and saved["reply_to_message_id"] == "msg_seed_1"
    invalid = {"spans": [{"offset": 2, "length": 1, "tags": "**"}]}
    assert _save(app, alice, cid, "A🙂B", 4, formatting=invalid)["type"] == "error"
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
        assert _save(app, alice, cid, "A🙂C", 5, formatting=formatting)["type"] == "error"
        assert _clear(app, alice, cid, 6)["type"] == "error"
    assert _list(app, bob, 7)["payload"]["drafts"] == []
    if storage:
        app = ServerApplication(**storage)
    desktop_two = _login(app, "alice", "alice_pw", "rich_draft_second", 8)
    assert _list(app, desktop_two, 9)["payload"]["drafts"] == [saved]

    def save_before_ack(**kwargs):
        result = send(**kwargs)
        app.drafts_service.save(alice["user_id"], cid, "A🙂C", formatting=formatting)
        return result

    send = app.chat_service.send_message
    with patch.object(app.chat_service, "send_message", side_effect=save_before_ack):
        assert _send(app, desktop_two, cid, "Old draft sent by another device", 10)["type"] == "message_deliver"
    draft, = _list(app, desktop_two, 11)["payload"]["drafts"]
    assert draft["formatting"] == formatting and draft["text"] == "A🙂C"
    assert _send(app, desktop_two, cid, "Send the current draft", 12)["type"] == "message_deliver"
    assert _list(app, desktop_two, 13)["payload"]["drafts"] == []


def scenario_formatted_draft():
    with TemporaryDirectory() as root:
        check_formatted_draft(db_file=str(Path(root) / "formatted-drafts.sqlite3"))
        check_formatted_draft(state_file=str(Path(root) / "formatted-drafts.json"))
    print("[ok ] formatted private draft restored across devices and protected from a late send")


def check_empty_reply_drafts(**storage: str) -> None:
    app = ServerApplication(**storage)
    alice = _login(app, "alice", "alice_pw", "empty_reply_desktop", 1)
    bob = _login(app, "bob", "bob_pw", "empty_reply_other", 2)
    peer = "conv_alice_bob"
    original_messages = list(app.state.conversations[peer].messages)
    formatting = {"spans": [{"offset": 0, "length": 3, "tags": "**"}], "blocks": []}
    for text, layout in (("", None), (" \n ", None), ("   ", formatting)):
        response = _save(app, alice, peer, text, 3, reply_to="msg_seed_1", formatting=layout)
        assert response["type"] == "draft_save_response", response
        assert not response["payload"]["cleared"]
        saved = response["payload"]["draft"]
        assert saved["text"] == text and saved["reply_to_message_id"] == "msg_seed_1"
        if layout:
            assert saved["formatting"] == layout
        assert _list(app, bob, 4)["payload"]["drafts"] == []
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned write fault")):
            assert _save(app, alice, peer, "", 5)["type"] == "error"
            assert _clear(app, alice, peer, 6)["type"] == "error"
        assert _list(app, alice, 7)["payload"]["drafts"] == [saved]
        conversation = app.state.conversations[peer]
        with patch.object(conversation, "participant_user_ids", ["u_bob"]):
            denied = _save(app, alice, peer, "", 8, reply_to="msg_seed_1")
            assert denied["type"] == "error"
            assert denied["payload"]["code"] == "conversation_access_denied"
            assert _list(app, alice, 9)["payload"]["drafts"] == []
        invalid_session = dict(alice, session_id="owned-invalid-session")
        assert _save(app, invalid_session, peer, "", 10, reply_to="msg_seed_1")["type"] == "error"
        app = ServerApplication(**storage)
        assert _list(app, alice, 11)["payload"]["drafts"] == [saved]
        assert app.state.conversations[peer].messages == original_messages
        # Cancelling Reply preserves input verbatim in the UI, but a remaining
        # blank ordinary draft must still clear, even when it has formatting.
        cancelled = _save(app, alice, peer, text, 12, formatting=layout)
        assert cancelled["payload"]["cleared"] and cancelled["payload"]["draft"]["text"] == ""
        app = ServerApplication(**storage)
        assert _list(app, alice, 13)["payload"]["drafts"] == []
        assert app.state.conversations[peer].messages == original_messages
    _save(app, alice, peer, "", 14, reply_to="msg_seed_1")
    ordinary = _save(app, alice, peer, "Keep ordinary input", 15)
    assert not ordinary["payload"]["cleared"]
    assert ordinary["payload"]["draft"]["reply_to_message_id"] == ""
    app = ServerApplication(**storage)
    assert _list(app, alice, 16)["payload"]["drafts"] == [ordinary["payload"]["draft"]]
    assert _clear(app, alice, peer, 17)["payload"]["cleared"]
    app = ServerApplication(**storage)
    assert _list(app, alice, 18)["payload"]["drafts"] == []


def scenario_empty_reply_durability() -> None:
    with TemporaryDirectory() as directory:
        check_empty_reply_drafts(state_file=str(Path(directory) / "empty-reply.json"))
        check_empty_reply_drafts(db_file=str(Path(directory) / "empty-reply.sqlite3"))
    print("[ok ] empty/blank Reply exact data, JSON/SQLite reload, scope, rollback and Cancel clear")


def main() -> int:
    scenarios = [
        scenario_save_then_list,
        scenario_empty_text_autoclears,
        scenario_clear_idempotent,
        scenario_save_unknown_conversation,
        scenario_save_non_participant,
        scenario_message_send_clears_draft,
        scenario_list_per_user_isolation,
        scenario_formatted_draft,
        scenario_empty_reply_durability,
    ]
    for s in scenarios:
        s()
    print(f"\nAll {len(scenarios)}/{len(scenarios)} scenarios passed.")
    return 0


DRAFT_ROUTES = ("save-new", "save-replace", "blank-clear", "explicit-clear", "send-clear-current")


def _draft_application(storage: dict[str, str]) -> ServerApplication:
    app = ServerApplication(clock=lambda: 1768435200.0, **storage)
    app.chat_service._now_ms = lambda: 1768435200000
    return app


def _draft_state(app: ServerApplication) -> dict:
    return {name: deepcopy(getattr(app.state, name)) for name in (
        "users", "account_settings", "conversations", "account_features", "avatar_blobs",
        "attachments", "history_views", "conversation_mutes", "conversation_preference_versions",
        "archived_conversations", "pinned_conversations", "drafts", "contacts",
    )}


def verify_draft_transaction(
    storage: dict[str, str], route: str, concurrent: bool, storage_name: str,
) -> dict:
    assert route in DRAFT_ROUTES
    app = _draft_application(storage)
    with local_server(app) as address, Peer(address) as owner, Peer(address) as companion, Peer(address) as other:
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        cid = "conv_alice_bob"
        key = (owner.actor, cid)
        formatting = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
        if route != "save-new":
            seeded = owner.request(MessageType.FORMATTED_DRAFT_SAVE_REQUEST, {
                "conversation_id": cid, "text": "Owned previous draft", "reply_to_message_id": "msg_seed_1",
                "formatting": formatting,
            })
            assert seeded["type"] == "draft_save_response", seeded
        assert other.request(MessageType.DRAFT_SAVE_REQUEST, {
            "conversation_id": cid, "text": "Other account draft",
        })["type"] == "draft_save_response"
        previous = app.drafts_service.get(owner.actor, cid)
        if route == "explicit-clear":
            operation, request = MessageType.DRAFT_CLEAR_REQUEST, {"conversation_id": cid}
        elif route == "send-clear-current":
            operation, request = MessageType.MESSAGE_SEND, {
                "conversation_id": cid, "text": "Owned committed message with failing draft clear",
            }
        else:
            operation = MessageType.FORMATTED_DRAFT_SAVE_REQUEST
            request = {"conversation_id": cid, "text": "   " if route == "blank-clear" else "Owned replacement draft",
                "formatting": {"spans": [{"offset": 0, "length": 3, "tags": "**"}], "blocks": []}
                    if route == "blank-clear" else formatting}
        before = _draft_state(app)
        original_save = app.state.save_runtime_state
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors, staged, server_threads = [], [], [], []

        def fail_save():
            if route == "send-clear-current" and app.state.drafts == before["drafts"]:
                return original_save()
            assert app.state.drafts != before["drafts"], "Draft fixture must reach actual mutation"
            staged.append(_draft_state(app))
            server_threads.append(threading.get_ident())
            entered.set()
            assert release.wait(10), "Owned draft pre-write barrier expired"
            raise OSError("Owned draft pre-write fault")

        def mutate():
            try:
                results.append(owner.request(operation, request))
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)

        def save_snapshot():
            started.set()
            try:
                original_save()
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=mutate, name="owned-draft-rpc")
        writer = threading.Thread(target=save_snapshot, name="owned-draft-snapshot")
        with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), "Independent snapshot crossed staged draft mutation"
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(staged) == len(results) == len(server_threads) == 1
        failed = deepcopy(before)
        if route == "send-clear-current":
            assert results[0]["type"] == "message_deliver", results
            failed["conversations"] = deepcopy(staged[0]["conversations"])
            committed = failed["conversations"][cid]
            original = before["conversations"][cid]
            assert committed.change_seq == original.change_seq + 1
            assert committed.messages[:-1] == original.messages
            assert committed.messages[-1]["text"] == request["text"]
            assert committed.messages[-1]["message_id"] == results[0]["payload"]["message_id"]
            assert committed.changes[:-1] == original.changes
        else:
            assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown", results
        assert _draft_state(app) == failed
        assert _draft_state(_draft_application(storage)) == failed
        listed = companion.request(MessageType.DRAFT_LIST_REQUEST, {})
        assert listed["type"] == "draft_list_response"
        if previous is None:
            assert listed["payload"]["drafts"] == []
        else:
            saved, = listed["payload"]["drafts"]
            assert saved["text"] == previous.text and saved["reply_to_message_id"] == previous.reply_to_message_id
            assert saved["formatting"] == previous.formatting and saved["updated_at_ms"] == previous.updated_at_ms
        recovery_operation = MessageType.DRAFT_CLEAR_REQUEST if route == "send-clear-current" else operation
        recovery_request = {"conversation_id": cid} if route == "send-clear-current" else request
        accepted = owner.request(recovery_operation, recovery_request)
        assert accepted["type"] == ("draft_clear_response" if recovery_operation == MessageType.DRAFT_CLEAR_REQUEST
            else "draft_save_response"), accepted
        expected = deepcopy(failed)
        clearing = route in ("blank-clear", "explicit-clear", "send-clear-current")
        if clearing:
            expected["drafts"].pop(key)
            assert accepted["payload"]["cleared"]
        else:
            expected["drafts"][key] = DraftRecord(owner.actor, cid, request["text"], "", 1768435200000, formatting)
            assert not accepted["payload"]["cleared"]
        assert _draft_state(app) == expected
        assert _draft_state(_draft_application(storage)) == expected
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Stale/empty draft must not save")):
            assert not app.drafts_service.clear_if_current(previous)
            if clearing:
                assert owner.request(MessageType.DRAFT_CLEAR_REQUEST, {"conversation_id": cid})["payload"]["cleared"] is False
        assert _draft_state(app) == expected
        own = companion.request(MessageType.DRAFT_LIST_REQUEST, {})["payload"]["drafts"]
        theirs = other.request(MessageType.DRAFT_LIST_REQUEST, {})["payload"]["drafts"]
        assert len(theirs) == 1 and theirs[0]["text"] == "Other account draft"
        if clearing:
            assert own == []
        else:
            assert len(own) == 1 and own[0]["text"] == request["text"]
    return {"passed": True, "route": route, "storage": storage_name, "concurrent": concurrent,
        "snapshot_blocked_through_complete_rollback": concurrent,
        "full13maps_failed_draft_excluded_and_recovery_durable": True,
        "other_account_formatting_reply_timestamp_and_stale_identity_preserved": True,
        "postcommit_message_success_preserved_on_conditional_clear_failure": route == "send-clear-current"}


def verify_draft_transactions_main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with TemporaryDirectory(prefix="draft-snapshot-transactions-") as directory:
        for route in DRAFT_ROUTES:
            for storage_name, key in (("json", "state_file"), ("sqlite", "db_file")):
                for concurrent in (False, True):
                    label = f"{route}-{storage_name}-{int(concurrent)}"
                    rows.append(verify_draft_transaction(
                        {key: str(Path(directory) / label)}, route, concurrent, storage_name,
                    ))
                    print("[ok] draft transaction", label, flush=True)
    assert len(rows) == 20
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_scenarios": 9,
            "all_original_functions_retained_and_original_main_exit_status_preserved": True,
        }, indent=2))


if __name__ == "__main__":
    original_exit_code = main()
    verify_draft_transactions_main()
    raise SystemExit(original_exit_code)
