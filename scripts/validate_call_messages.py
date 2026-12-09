"""Verify actual call results, linked chat history and durable deletion over TCP."""
from __future__ import annotations

import argparse
from copy import deepcopy
from pathlib import Path
import sys
import tempfile
import threading
import time
import subprocess
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import CallHistoryRecord


CONVERSATION = "conv_alice_bob"


def history(peer: Peer) -> list[dict]:
    reply = peer.request(MessageType.CALL_HISTORY_LIST_REQUEST, {"limit": 100})
    assert reply["type"] == "call_history_response", "Call history request failed"
    return reply["payload"]["entries"]


def messages(peer: Peer) -> list[dict]:
    reply = peer.request(MessageType.CONVERSATION_SYNC, {})
    assert reply["type"] == MessageType.CONVERSATION_SYNC.value, "Conversation sync request failed"
    conversation = next(item for item in reply["payload"]["conversations"]
                        if item["conversation_id"] == CONVERSATION)
    return conversation["messages"]


def invite(caller: Peer, callee: Peer, kind: str = "audio") -> str:
    reply = caller.request(MessageType.CALL_INVITE_REQUEST, {
        "callee_user_id": callee.actor, "kind": kind,
    })
    assert reply["type"] == "call_state", "Could not create the owned call"
    return reply["payload"]["call_id"]


def finish(caller: Peer, identifier: str) -> None:
    assert caller.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})["type"] == "call_state"


def reference(peer: Peer, identifier: str) -> dict:
    entry = next(item for item in history(peer) if item["call_id"] == identifier)
    assert entry["conversation_id"] == CONVERSATION and entry["message_id"]
    return entry


def has_message(peer: Peer, identifier: str) -> bool:
    return any(item["message_id"] == identifier and not item["deleted"] for item in messages(peer))


def private_or_shared_call_delete(peer: Peer, identifier: str, request: str, everyone: bool) -> dict:
    return peer.request(MessageType.CALL_HISTORY_DELETE_REQUEST, {
        "call_ids": [identifier], "for_everyone": everyone, "request_id": request,
    })


def chat_delete(peer: Peer, identifier: str, request: str, everyone: bool) -> dict:
    return peer.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
        "conversation_id": CONVERSATION, "message_ids": [identifier],
        "for_everyone": everyone, "request_id": request,
    })


def verify_calls(**storage) -> None:
    clock = [time.time()]
    app = ServerApplication(clock=lambda: clock[0], **storage)
    conversation = app.state.conversations[CONVERSATION]
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        identifier = invite(alice, bob, "video")
        clock[0] += 1
        assert bob.request(MessageType.CALL_ACCEPT_REQUEST, {"call_id": identifier})["type"] == "call_state"
        clock[0] += 4
        snapshot = deepcopy((conversation.messages, conversation.changes, conversation.change_seq,
                             app.state.call_history, app.state.history_views))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned call result failure")):
            assert alice.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})["payload"]["code"] == "unknown"
        assert snapshot == (conversation.messages, conversation.changes, conversation.change_seq,
                            app.state.call_history, app.state.history_views), "Failed finish split history/message state"
        assert app.state.calls[identifier].state == "accepted", "Failed finish ended the runtime call"
        saves = []
        save = app.state.save_runtime_state

        def observed_save():
            saves.append(True)
            save()

        with patch.object(app.state, "save_runtime_state", side_effect=observed_save):
            finish(alice, identifier)
            repeated = alice.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})
            assert repeated["payload"]["code"] == "call_already_terminal"
        assert len(saves) == 1, "Terminal retry wrote or duplicated a call result"
        linked = reference(alice, identifier)
        assert reference(bob, identifier)["message_id"] == linked["message_id"]
        action = {"call_id": identifier, "kind": "video", "outcome": "ended", "duration_ms": 4000}
        assert alice.expect_delivery(linked["message_id"])["call_action"] == action
        assert bob.expect_delivery(linked["message_id"])["call_action"] == action
        assert next(item for item in messages(alice) if item["message_id"] == linked["message_id"])["call_action"] == action

        # Authority belongs to the service, even if a client bypasses its menu.
        requests = [
            (MessageType.MESSAGE_EDIT, {"text": "changed"}),
            (MessageType.MESSAGE_FORWARD, {"source_conversation_id": CONVERSATION,
                                          "source_message_id": linked["message_id"],
                                          "target_conversation_id": CONVERSATION}),
            (MessageType.MESSAGE_PIN, {"pinned": True}),
            (MessageType.MESSAGE_REACTION, {"emoji": "+1"}),
        ]
        for kind, options in requests:
            body = {"conversation_id": CONVERSATION, "message_id": linked["message_id"], **options}
            reply = alice.request(kind, body)
            code = "message_edit_denied" if kind == MessageType.MESSAGE_EDIT else "conversation_permission_denied"
            assert reply["type"] == "error" and reply["payload"]["code"] == code, "Forbidden call mutation succeeded"
        forged = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION, "text": "Video call", "call_action": action,
        })
        assert forged["type"] == "message_deliver" and forged["payload"].get("call_action") is None
        ordinary = forged["payload"]["message_id"]
        assert alice.request(MessageType.MESSAGE_EDIT, {
            "conversation_id": CONVERSATION, "message_id": ordinary, "text": "ordinary edited text",
        })["type"] == "message_edited", "Call restriction blocked an ordinary message"

        hidden = invite(alice, bob)
        finish(alice, hidden)
        hidden_message = reference(alice, hidden)["message_id"]
        before = deepcopy((app.state.call_history, app.state.history_views,
                           conversation.messages, conversation.changes, conversation.change_seq))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned linked delete failure")):
            assert private_or_shared_call_delete(alice, hidden, "a" * 32, False)["type"] == "error"
        assert before == (app.state.call_history, app.state.history_views,
                          conversation.messages, conversation.changes, conversation.change_seq)
        assert private_or_shared_call_delete(alice, hidden, "a" * 32, False)["type"] == "call_history_changed"
        assert not has_message(alice, hidden_message) and has_message(bob, hidden_message)
        assert all(item["call_id"] != hidden for item in history(alice))
        assert any(item["call_id"] == hidden for item in history(bob))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("replay must not save")):
            assert private_or_shared_call_delete(alice, hidden, "a" * 32, False)["type"] == "call_history_changed"

        removed = invite(alice, bob, "video")
        finish(alice, removed)
        removed_message = reference(alice, removed)["message_id"]
        assert private_or_shared_call_delete(bob, removed, "b" * 32, True)["type"] == "call_history_changed"
        assert not has_message(alice, removed_message) and not has_message(bob, removed_message)
        tombstone = next(item for item in conversation.messages if item["message_id"] == removed_message)
        assert tombstone["deleted"] and "call_action" not in tombstone

        from_chat = invite(alice, bob)
        finish(alice, from_chat)
        from_chat_message = reference(alice, from_chat)["message_id"]
        assert chat_delete(alice, from_chat_message, "c" * 32, False)["type"] == "message_delete_batch_response"
        assert all(item["call_id"] != from_chat for item in history(alice))
        assert any(item["call_id"] == from_chat for item in history(bob))
        assert chat_delete(bob, from_chat_message, "d" * 32, True)["type"] == "message_delete_batch_response"
        assert all(item["call_id"] != from_chat for item in history(bob))
        assert all(item["call_id"] != from_chat for item in app.account_lifecycle_service.export(bob.actor)["call_history"])
        assert chat_delete(bob, "msg_1", "e" * 32, True)["payload"]["code"] == "message_delete_denied"

        legacy = CallHistoryRecord("call_legacy", alice.actor, bob.actor, "audio", "canceled", 1, 0, 2)
        app.state.call_history[legacy.call_id] = legacy
        app.state.save_runtime_state()
        old = next(item for item in history(alice) if item["call_id"] == legacy.call_id)
        assert old["conversation_id"] == old["message_id"] == "", "Legacy history fabricated a message"
        expected_alice = {item["call_id"] for item in history(alice)}
        expected_bob = {item["call_id"] for item in history(bob)}
    restored = ServerApplication(**storage)
    with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert {item["call_id"] for item in history(alice)} == expected_alice
        assert {item["call_id"] for item in history(bob)} == expected_bob
        assert reference(alice, identifier)["message_id"] == linked["message_id"]
        assert not has_message(alice, hidden_message) and has_message(bob, hidden_message)
    print("[ok] real call/message atomic finish, delivery, authority, private/shared deletion and reload")


def verify_new_conversation(**storage) -> None:
    app = ServerApplication(**storage)
    app.state.conversations.clear()
    app.state.save_runtime_state()
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        identifier = invite(alice, bob)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned new chat failure")):
            reply = alice.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})
            assert reply["payload"]["code"] == "unknown"
        assert not app.state.conversations and identifier not in app.state.call_history
        assert app.state.calls[identifier].state == "ringing"
        finish(alice, identifier)
        entry, = history(alice)
        conversation_id = entry["conversation_id"]
        assert conversation_id and entry["message_id"] and entry["message_version"] > 0
        assert len(app.state.conversations) == 1
        for peer in (alice, bob):
            reply = peer.request(MessageType.CONVERSATION_SYNC, {})
            conversation, = reply["payload"]["conversations"]
            assert conversation["conversation_id"] == conversation_id
            message, = conversation["messages"]
            assert message["message_id"] == entry["message_id"]
            assert message["call_action"]["call_id"] == identifier
    restored = ServerApplication(**storage)
    record = restored.state.call_history[identifier]
    assert record.conversation_id == conversation_id and record.message_id == entry["message_id"]
    assert len(restored.state.conversations[conversation_id].messages) == 1
    print("[ok] call without an existing chat rolls back its new conversation and retries durably")


def verify_clear_and_expiry(**storage) -> None:
    clock = [time.time()]
    app = ServerApplication(clock=lambda: clock[0], **storage)
    app.chat_service._now_ms = lambda: int(clock[0] * 1000)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        cleared = invite(alice, bob)
        finish(alice, cleared)
        assert alice.request(MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST, {
            "conversation_id": CONVERSATION, "remove": False, "for_everyone": False,
        })["type"] == "conversation_history_updated"
        assert not history(alice) and len(history(bob)) == 1
        assert not app.account_lifecycle_service.export(alice.actor)["call_history"]
        app.state.conversations[CONVERSATION].auto_delete_seconds = 5
        expired = invite(alice, bob)
        finish(alice, expired)
        assert any(item["call_id"] == expired for item in history(alice)), "A new call did not reopen history"
        clock[0] += 6
        # Sync invokes the actual expiry queue and durable tombstone path.
        messages(alice)
        assert all(item["call_id"] != expired for item in history(alice))
        assert all(item["call_id"] != expired for item in history(bob))
    print("[ok] private history clear, reopen and actual expiry keep linked call history consistent")


def verify_pending_rollback(**storage) -> None:
    app = ServerApplication(**storage)
    entered, release = threading.Event(), threading.Event()
    reached = {kind: threading.Event() for kind in ("history", "sync")}
    finished = {kind: threading.Event() for kind in ("finish", "history", "sync")}
    results, failures = {}, []
    dispatch = app.dispatch

    def observed_dispatch(message, **options):
        kind = message.get("type")
        if kind == MessageType.CALL_HISTORY_LIST_REQUEST.value:
            reached["history"].set()
        elif kind == MessageType.CONVERSATION_SYNC.value:
            reached["sync"].set()
        return dispatch(message, **options)

    app.dispatch = observed_dispatch
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as reader:
        alice.login("alice")
        bob.login("bob")
        login = reader.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "call-message-snapshot-reader",
        })
        assert login["type"] == "login_response"
        reader.credential = login["payload"]["session_id"]
        reader.actor = login["payload"]["user_id"]
        identifier = invite(alice, bob, "video")
        assert bob.request(MessageType.CALL_ACCEPT_REQUEST, {"call_id": identifier})["type"] == "call_state"

        def fail_save():
            entered.set()
            assert release.wait(5), "Owned rollback release did not arrive"
            raise OSError("owned delayed call result failure")

        def run(kind, operation):
            try:
                results[kind] = operation()
            except Exception as error:
                failures.append(type(error).__name__)
            finally:
                finished[kind].set()

        workers = [
            threading.Thread(target=run, args=("finish", lambda: alice.request(
                MessageType.CALL_END_REQUEST, {"call_id": identifier}))),
            threading.Thread(target=run, args=("history", lambda: history(bob))),
            threading.Thread(target=run, args=("sync", lambda: messages(reader))),
        ]
        with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
            workers[0].start()
            try:
                assert entered.wait(5), "Call writer did not reach its save boundary"
                for worker in workers[1:]:
                    worker.start()
                assert all(event.wait(3) for event in reached.values()), "Concurrent read did not reach dispatch"
                assert not finished["history"].wait(.2), "History exposed an uncommitted call result"
                assert not finished["sync"].wait(.2), "Sync exposed an uncommitted call message"
            finally:
                release.set()
                for worker in workers:
                    if worker.ident is not None:
                        worker.join(8)
        assert not failures and all(not worker.is_alive() for worker in workers)
        assert results["finish"]["payload"]["code"] == "unknown"
        assert results["history"] == [] and all(item.get("call_action") is None for item in results["sync"])
        assert identifier not in app.state.call_history and app.state.calls[identifier].state == "accepted"
        finish(alice, identifier)
        assert reference(alice, identifier)["message_id"], "Call could not recover after rollback"
    print("[ok] actual concurrent history/sync wait for failed call/message persistence and observe rollback")


def verify_export_rollback(operation: str, **storage) -> None:
    clock = [time.time()]
    app = ServerApplication(clock=lambda: clock[0], **storage)
    app.chat_service._now_ms = lambda: int(clock[0] * 1000)
    export_entered, allow_export = threading.Event(), threading.Event()
    save_entered, release_save = threading.Event(), threading.Event()
    export_done = threading.Event()
    results, failures = {}, []
    original_export = app.account_lifecycle_service.export

    def controlled_export(actor):
        export_entered.set()
        assert allow_export.wait(5), "Export release did not arrive"
        return original_export(actor)

    def failed_save():
        save_entered.set()
        assert release_save.wait(5), "Mutation release did not arrive"
        raise OSError("owned export/mutation rollback")

    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as reader:
        alice.login("alice")
        bob.login("bob")
        login = reader.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "call-export-reader",
        })
        assert login["type"] == "login_response"
        reader.actor = login["payload"]["user_id"]
        reader.credential = login["payload"]["session_id"]
        if operation == "expiry":
            app.state.conversations[CONVERSATION].auto_delete_seconds = 5
        identifier = invite(alice, bob)
        finish(alice, identifier)
        linked = reference(alice, identifier)["message_id"]

        def mutate():
            if operation == "batch":
                return chat_delete(alice, linked, "f" * 32, False)
            if operation == "legacy":
                return alice.request(MessageType.MESSAGE_DELETE, {
                    "conversation_id": CONVERSATION, "message_id": linked,
                })
            if operation == "clear":
                return alice.request(MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST, {
                    "conversation_id": CONVERSATION, "remove": False, "for_everyone": False,
                })
            assert operation == "expiry"
            return app.chat_service.expire_messages(now_ms=int(clock[0] * 1000) + 6000)

        def run(name, action):
            try:
                results[name] = action()
            except Exception as error:
                failures.append(type(error).__name__)
            finally:
                if name == "export":
                    export_done.set()

        workers = [
            threading.Thread(target=run, args=("export", lambda: reader.request(
                MessageType.ACCOUNT_EXPORT_REQUEST, {}))),
            threading.Thread(target=run, args=("mutation", mutate)),
        ]
        with patch.object(app.account_lifecycle_service, "export", side_effect=controlled_export), \
                patch.object(app.state, "save_runtime_state", side_effect=failed_save):
            workers[0].start()
            try:
                assert export_entered.wait(5), "Authenticated export did not reach its service"
                workers[1].start()
                assert save_entered.wait(5), "Mutation did not reach its save boundary"
                allow_export.set()
                assert not export_done.wait(.2), "Export exposed uncommitted call visibility"
            finally:
                release_save.set()
                allow_export.set()
                for worker in workers:
                    if worker.ident is not None:
                        worker.join(8)
        assert not failures and all(not worker.is_alive() for worker in workers)
        if operation != "expiry":
            assert results["mutation"]["payload"]["code"] == "unknown"
        assert results["export"]["type"] == "account_export_response"
        assert {item["call_id"] for item in results["export"]["payload"]["call_history"]} == {identifier}
        assert reference(alice, identifier)["message_id"] == linked and has_message(alice, linked)
    print(f"[ok] authenticated export waits for failed {operation} mutation and sees restored call history")


def seed_linked_calls(app: ServerApplication, size: int, messages: list | None = None):
    conversation = app.state.conversations[CONVERSATION]
    conversation.messages = messages if messages is not None else []
    for number in range(size):
        call_id, message_id = f"call_scale_{number}", f"message_scale_{number}"
        conversation.messages.append({
            "message_id": message_id, "sender_user_id": "u_alice", "text": "Voice call",
            "created_at_ms": number + 1,
            "call_action": {"call_id": call_id, "kind": "audio", "outcome": "canceled", "duration_ms": 0},
        })
        app.state.call_history[call_id] = CallHistoryRecord(
            call_id, "u_alice", "u_bob", "audio", "canceled", number + 1, 0, number + 2,
            conversation_id=CONVERSATION, message_id=message_id, message_version=number + 1,
        )
    return conversation


def verify_lookup_scaling() -> None:
    class CountedMessages(list):
        visits = 0
        poll_visits = 0

        def __iter__(self):
            # Canonical poll maintenance has its own bounded whole-list passes.
            # Keep the original call-index limit independent of durable save work.
            canonical_poll_scan = sys._getframe(1).f_globals.get("__name__") == "server.server.poll_records"
            for item in super().__iter__():
                if canonical_poll_scan:
                    self.poll_visits += 1
                else:
                    self.visits += 1
                yield item

    app = ServerApplication()
    size = 1000
    conversation = seed_linked_calls(app, size, CountedMessages())
    page = app.call_session_service.list_history("u_alice", "", 100)
    assert len(page.entries) == 100 and page.next_before
    assert conversation.messages.visits == size, "History repeatedly scanned the same message list"
    conversation.messages.visits = 0
    assert len(app.account_lifecycle_service.export("u_alice")["call_history"]) == size
    assert conversation.messages.visits <= 3 * size, "Export repeatedly scanned linked messages"
    selected = [entry.call_id for entry in page.entries]
    conversation.messages.visits = 0
    conversation.messages.poll_visits = 0
    app.call_session_service.delete_history_batch("u_alice", selected, False)
    assert conversation.messages.visits <= 2 * size, "Private deletion repeatedly scanned linked messages"
    assert conversation.messages.poll_visits <= 2 * size, "Private deletion repeatedly scanned canonical polls"
    remaining = app.call_session_service.list_history("u_alice", "", 100).entries
    assert not set(selected).intersection(entry.call_id for entry in remaining)
    assert len(app.call_session_service.list_history("u_bob", "", 100).entries) == 100
    conversation.messages.visits = 0
    conversation.messages.poll_visits = 0
    app.call_session_service.delete_history("u_bob", "", True, True)
    assert conversation.messages.visits <= 2 * size, "Shared deletion repeatedly scanned linked messages"
    assert conversation.messages.poll_visits <= 2 * size, "Shared deletion repeatedly scanned canonical polls"
    assert not app.state.call_history and all(item.get("deleted") for item in conversation.messages)
    assert not app.call_session_service.list_history("u_alice", "", 100).entries
    print("[ok] fixture-only 1000-record history/export/delete work is linear in message visits; fresh reads see deletion")


def verify_large_batch(**storage) -> None:
    app = ServerApplication(**storage)
    size = 3000
    conversation = seed_linked_calls(app, size)
    conversation.messages.append({
        "message_id": "keep", "sender_user_id": "u_alice", "text": "Keep this ordinary message",
        "created_at_ms": size + 1,
    })
    app.state.save_runtime_state()
    identifiers = list(app.state.call_history)
    message_ids = {message["message_id"] for message in conversation.messages if message["message_id"] != "keep"}
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as observer:
        alice.login("alice")
        bob.login("bob")
        login = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "call-batch-observer",
        })
        assert login["type"] == "login_response"
        observer.actor = login["payload"]["user_id"]
        observer.credential = login["payload"]["session_id"]
        request = {"call_ids": identifiers, "for_everyone": False, "request_id": "a" * 32}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned large delete failure")):
            assert bob.request(MessageType.CALL_HISTORY_DELETE_REQUEST, request)["payload"]["code"] == "unknown"
        assert all(not record.hidden_for_user_ids for record in app.state.call_history.values())
        assert not app.state.history_views and not any(message.get("deleted") for message in conversation.messages)
        assert bob.request(MessageType.CALL_HISTORY_DELETE_REQUEST, request)["type"] == "call_history_changed"
        assert history(bob) == history(observer) == [] and len(history(alice)) == 100
        for peer in (bob, observer):
            events = [event["payload"] for event in peer.pending if event["type"] == "message_deleted"]
            assert len(events) == 1 and set(events[0]["message_ids"]) == message_ids
            assert events[0]["message_id"] in message_ids
        assert not any(event["type"] == "message_deleted" for event in alice.pending)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("receipt must not save")):
            assert bob.request(MessageType.CALL_HISTORY_DELETE_REQUEST, request)["type"] == "call_history_changed"
        request = {"call_ids": identifiers, "for_everyone": True, "request_id": "b" * 32}
        assert alice.request(MessageType.CALL_HISTORY_DELETE_REQUEST, request)["type"] == "call_history_changed"
        assert history(alice) == history(bob) == history(observer) == []
        for peer, expected in ((alice, 1), (bob, 2), (observer, 2)):
            events = [event["payload"] for event in peer.pending if event["type"] == "message_deleted"]
            assert len(events) == expected and all(set(event["message_ids"]) == message_ids for event in events)
    restored = ServerApplication(**storage)
    assert not restored.state.call_history
    assert all(message.get("deleted") and "call_action" not in message
               for message in restored.state.conversations[CONVERSATION].messages if message["message_id"] != "keep")
    assert not restored.state.conversations[CONVERSATION].messages[-1].get("deleted")
    print("[ok] real TCP 3000-call private/shared batches, coalesced pushes, rollback, receipt replay and reload")


def verify_core(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        child = subprocess.run([str(binary.resolve()), str(address[1]), "service"],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        assert child.returncode == 0, child.stdout.decode(errors="replace")
    print("[ok] Qt-free production SDK real call, typed history/message link and coupled deletion")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    verify_lookup_scaling()
    with tempfile.TemporaryDirectory(prefix="telegram-call-messages-") as temporary:
        root = Path(temporary)
        verify_calls(db_file=str(root / "calls.sqlite3"))
        verify_calls(state_file=str(root / "calls.json"))
        verify_new_conversation(db_file=str(root / "new-chat.sqlite3"))
        verify_large_batch(db_file=str(root / "large-batch.sqlite3"))
        verify_clear_and_expiry(db_file=str(root / "expiry.sqlite3"))
        verify_pending_rollback(db_file=str(root / "rollback.sqlite3"))
        for operation in ("batch", "legacy", "clear", "expiry"):
            verify_export_rollback(operation, db_file=str(root / f"export-{operation}.sqlite3"))
        if args.binary is not None:
            if not args.binary.is_file():
                parser.error("--binary must be a built call_message_test executable")
            verify_core(args.binary, db_file=str(root / "core.sqlite3"))
        else:
            print("UNVERIFIED C++ SDK: provide --binary call_message_test after building client_core")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
