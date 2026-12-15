"""Real account-private/shared deletion, durable receipts and optional C++ SDK checks."""
from __future__ import annotations

import argparse
import base64
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageEditedPayload, MessageType, ServiceError
from server.server.services.message_deletion_receipts import FEATURE_KEY, RECEIPT_TTL_MS
from scripts.validate_connection_resume import Peer, local_server, process_server, send

CONVERSATION = "conv_alice_bob"
REQUEST = MessageType.MESSAGE_DELETE_BATCH_REQUEST


def seed(app: ServerApplication) -> None:
    app.state.conversations[CONVERSATION].messages = [
        {"message_id": "owned_1", "sender_user_id": "u_alice", "text": "first owned body",
         "created_at_ms": 1000},
        {"message_id": "owned_2", "sender_user_id": "u_alice", "text": "second owned body",
         "created_at_ms": 2000},
        {"message_id": "incoming_1", "sender_user_id": "u_bob", "text": "incoming searchable body",
         "created_at_ms": 3000},
    ]
    app.state.save_runtime_state()


def login(peer: Peer, user: str, device: str) -> None:
    response = peer.request(MessageType.LOGIN_REQUEST, {
        "username": user, "password": user + "_pw", "device_id": "message-deletion-" + device,
    })
    assert response["type"] == "login_response", "Owned login failed"
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def payload(ids: list[str], everyone: bool, nonce: str) -> dict:
    return {"conversation_id": CONVERSATION, "message_ids": ids,
            "for_everyone": everyone, "request_id": nonce}


def snapshot(peer: Peer) -> dict:
    response = peer.request(MessageType.CONVERSATION_SYNC, {})
    assert response["type"] == "conversation_sync", response.get("type")
    return next(row for row in response["payload"]["conversations"]
                if row["conversation_id"] == CONVERSATION)


def message_ids(row: dict) -> set[str]:
    return {message["message_id"] for message in row["messages"]}


def durable_visibility(**storage) -> None:
    app = ServerApplication(**storage)
    seed(app)
    image = app.chat_service.send_attachment_message(
        conversation_id=CONVERSATION, sender_user_id="u_bob", caption="owned attachment fixture",
        filename="fixture.txt", mime_type="text/plain", content_b64=base64.b64encode(b"fixture").decode(),
        declared_size_bytes=7,
    )
    with local_server(app) as address, Peer(address) as alice, Peer(address) as observer, Peer(address) as bob:
        login(alice, "alice", "actor")
        login(observer, "alice", "observer")
        login(bob, "bob", "other")
        before = snapshot(alice)
        snapshot(observer)
        snapshot(bob)
        alice.pending.clear()
        observer.pending.clear()
        bob.pending.clear()
        selected = ["owned_1", "incoming_1", image.message_id]
        request = payload(selected, False, "a" * 32)
        response = alice.request(REQUEST, request)
        assert response["type"] == "message_delete_batch_response", (
            response.get("type"), response.get("payload", {}).get("code"),
        )
        assert response["payload"]["deleted_message_ids"] == selected
        own, mirror, other = snapshot(alice), snapshot(observer), snapshot(bob)
        assert not set(selected) & message_ids(own)
        assert message_ids(own) == message_ids(mirror)
        assert set(selected) <= message_ids(other)
        assert own["unread_count"] == 0 and other["unread_count"] > 0
        assert {event["payload"]["message_id"] for event in observer.pending
                if event["type"] == "message_deleted"} == set(selected)
        assert not any(event["type"] == "message_deleted" for event in bob.pending)
        app._fanout_to_users(
            user_ids=["u_alice"], origin_session_id=alice.credential, actor_user_id="u_bob",
            message_type=MessageType.MESSAGE_EDITED,
            payload=MessageEditedPayload(CONVERSATION, "incoming_1", "must remain hidden", "u_bob"),
            correlation_id="owned-hidden-content-check", include_hidden_deletions=True,
        )
        snapshot(observer)
        assert not any(event["type"] == "message_edited" for event in observer.pending)
        delta = alice.request(MessageType.CONVERSATION_SYNC, {
            "cursors": {CONVERSATION: before["messages"][-1]["message_id"]},
            "versions": {CONVERSATION: before["version"]},
        })["payload"]["conversations"]
        assert len(delta) == 1 and delta[0]["full_snapshot"]
        assert not set(selected) & message_ids(delta[0])
        assert not app.chat_service.search_messages(user_id="u_alice", query="incoming")[0]
        assert app.chat_service.search_messages(user_id="u_bob", query="incoming")[0]
        try:
            app.chat_service.fetch_attachment(attachment_id=image.attachment_id, requester_user_id="u_alice")
        except ServiceError as error:
            assert error.code == ErrorCode.ATTACHMENT_ACCESS_DENIED
        else:
            raise AssertionError("Account-hidden attachment remained accessible")
        assert app.chat_service.fetch_attachment(
            attachment_id=image.attachment_id, requester_user_id="u_bob",
        ).content_b64 == base64.b64encode(b"fixture").decode()
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Replay saved again")):
            assert alice.request(REQUEST, request)["type"] == "message_delete_batch_response"
        conflict = alice.request(REQUEST, payload(["owned_2"], False, "a" * 32))
        assert conflict["type"] == "error" and conflict["payload"]["code"] == "invalid_input_payload"
        assert "owned_2" in message_ids(snapshot(alice))
        # The same opaque nonce belongs to separate account namespaces.
        assert bob.request(REQUEST, payload(["owned_1"], False, "a" * 32))["type"] == "message_delete_batch_response"
    restored = ServerApplication(**storage)
    assert not set(selected) & {m.message_id for m in restored.chat_service.sync_for_user("u_alice")[0].messages}
    assert "incoming_1" in {m.message_id for m in restored.chat_service.sync_for_user("u_bob")[0].messages}
    assert FEATURE_KEY in restored.state.account_features["u_alice"]
    assert restored.chat_service.fetch_attachment(
        attachment_id=image.attachment_id, requester_user_id="u_bob",
    ).content_b64 == base64.b64encode(b"fixture").decode()
    with patch.object(restored.state, "save_runtime_state", side_effect=AssertionError("Restart replay saved")):
        assert restored.chat_service.delete_messages(
            actor_user_id="u_alice", **request,
        ).deleted_message_ids == selected
    print("[ok] actual TCP own visibility, account-only push, unread/search/attachment guards and restart receipts")


def atomic_permissions_and_rollback(**storage) -> None:
    app = ServerApplication(**storage)
    seed(app)
    app.chat_service.edit_message(
        conversation_id=CONVERSATION, actor_user_id="u_alice",
        message_id="owned_1", new_text="edited before deletion",
    )
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        login(alice, "alice", "atomic")
        login(bob, "bob", "atomic-other")
        before = copy.deepcopy(app.state.conversations[CONVERSATION])
        denied = alice.request(REQUEST, payload(["owned_1", "incoming_1"], True, "b" * 32))
        assert denied["type"] == "error" and denied["payload"]["code"] == "message_delete_denied"
        assert app.state.conversations[CONVERSATION] == before
        for everyone in (False, True):
            request = payload(["owned_1", "owned_2"], everyone, ("c" if everyone else "d") * 32)
            original = copy.deepcopy((app.state.conversations[CONVERSATION], app.state.history_views,
                                      app.state.account_features, app.state.attachments))
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned disk failure")):
                failed = alice.request(REQUEST, request)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
            assert original == (app.state.conversations[CONVERSATION], app.state.history_views,
                                app.state.account_features, app.state.attachments)
        successful = alice.request(REQUEST, payload(["owned_1", "owned_2"], True, "e" * 32))
        assert successful["type"] == "message_delete_batch_response", (
            successful.get("type"), successful.get("payload", {}).get("code"),
        )
        rows = snapshot(bob)
        assert all(row["deleted"] and not row["text"] for row in rows["messages"]
                   if row["message_id"] in {"owned_1", "owned_2"})
        assert all(not change.get("text") for change in app.state.conversations[CONVERSATION].changes
                   if change.get("message_id") in {"owned_1", "owned_2"})
        assert {event["payload"]["message_id"] for event in bob.pending
                if event["type"] == "message_deleted"} == {"owned_1", "owned_2"}
        # Legacy callers keep the same message_delete request and response.
        legacy = bob.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": CONVERSATION, "message_id": "incoming_1",
        })
        assert legacy["type"] == "message_deleted"
        # Receipt replay must not depend on retaining every old target row.
        conversation = app.state.conversations[CONVERSATION]
        conversation.messages = [row for row in conversation.messages
                                 if row["message_id"] not in {"owned_1", "owned_2"}]
        app.state.save_runtime_state()
    restored = ServerApplication(**storage)
    assert all(message.get("deleted") for message in restored.state.conversations[CONVERSATION].messages)
    with patch.object(restored.state, "save_runtime_state", side_effect=AssertionError("Absent-target replay saved")):
        assert restored.chat_service.delete_messages(
            actor_user_id="u_alice", **payload(["owned_1", "owned_2"], True, "e" * 32),
        ).deleted_message_ids == ["owned_1", "owned_2"]
    print("[ok] all-or-nothing permissions/save rollback, shared pushes, durable tombstones and legacy compatibility")


def malformed_and_receipt_bounds() -> None:
    app = ServerApplication()
    seed(app)
    with local_server(app) as address, Peer(address) as alice:
        login(alice, "alice", "malformed")
        invalid = [
            {"message_ids": []}, {"message_ids": "owned_1"}, {"message_ids": ["owned_1", "owned_1"]},
            {"message_ids": [False]}, {"message_ids": ["x" * 257]},
            {"message_ids": [str(index) for index in range(101)]}, {"for_everyone": 1},
            {"for_everyone": "false"}, {"request_id": ""}, {"request_id": True},
            {"request_id": "f" * 33}, {"conversation_id": []},
        ]
        for override in invalid:
            response = alice.request(REQUEST, payload(["owned_1"], False, "f" * 32) | override)
            assert response["type"] == "error", override
            assert FEATURE_KEY not in app.state.account_features.get("u_alice", {})
        scheduled = app.chat_service.send_message(
            conversation_id=CONVERSATION, sender_user_id="u_alice", text="private future message",
            scheduled_at_ms=app.chat_service._now_ms() + 86_400_000,
        )
        response = alice.request(REQUEST, payload(["owned_1", scheduled.message_id], True, "f" * 32))
        assert response["type"] == "error" and response["payload"]["code"] == "unknown_message"
        assert "owned_1" in message_ids(snapshot(alice))
        with patch("server.server.services.message_deletion_receipts.MAX_RECEIPTS_PER_ACCOUNT", 1):
            assert alice.request(REQUEST, payload(["owned_1"], False, "1" * 32))["type"] == "message_delete_batch_response"
            denied = alice.request(REQUEST, payload(["owned_2"], False, "2" * 32))
            assert denied["type"] == "error" and denied["payload"]["code"] == "rate_limited"
            assert "owned_2" in message_ids(snapshot(alice))
            now = app.chat_service._now_ms()
            with patch.object(app.chat_service, "_now_ms", return_value=now + RECEIPT_TTL_MS + 1):
                assert alice.request(REQUEST, payload(["owned_2"], False, "2" * 32))["type"] == "message_delete_batch_response"
        entries = app.state.account_features["u_alice"][FEATURE_KEY]
        assert set(entries) == {"2" * 32}
        assert set(entries["2" * 32]) == {"fingerprint", "created_at_ms"}
    print("[ok] malformed selection/bool/nonce boundaries and bounded expired receipt retention")


def attachment_lifetime(**storage) -> None:
    app = ServerApplication(**storage)
    seed(app)
    attached = app.chat_service.send_attachment_message(
        conversation_id=CONVERSATION, sender_user_id="u_alice", caption="shared fixture bytes",
        filename="retained.txt", mime_type="text/plain", content_b64=base64.b64encode(b"retained").decode(),
        declared_size_bytes=8,
    )
    saved, _ = app.chat_service.open_direct("u_alice", "u_alice")
    forwarded = app.chat_service.forward_message(
        source_conversation_id=CONVERSATION, source_message_id=attached.message_id,
        target_conversation_id=saved.conversation_id, actor_user_id="u_alice",
    )
    request = dict(conversation_id=CONVERSATION, actor_user_id="u_alice",
                   message_ids=[attached.message_id], for_everyone=True, request_id="4" * 32)
    previous = copy.deepcopy(app.state.attachments)
    blob = (Path(storage["attachment_dir"]) / previous[attached.attachment_id].storage_key
            if storage.get("attachment_dir") else None)
    if blob:
        assert blob.read_bytes() == b"retained"
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned attachment save failure")):
        try:
            app.chat_service.delete_messages(**request)
        except ServiceError as error:
            assert error.code == ErrorCode.UNKNOWN
        else:
            raise AssertionError("Failed attachment deletion was accepted")
    assert app.state.attachments == previous
    if blob:
        assert blob.read_bytes() == b"retained"
    app.chat_service.delete_messages(**request)
    assert app.state.attachments[attached.attachment_id].conversation_id == saved.conversation_id
    if blob:
        assert blob.read_bytes() == b"retained"
    assert app.chat_service.fetch_attachment(
        attachment_id=attached.attachment_id, requester_user_id="u_alice",
    ).content_b64 == base64.b64encode(b"retained").decode()
    try:
        app.chat_service.fetch_attachment(attachment_id=attached.attachment_id, requester_user_id="u_bob")
    except ServiceError as error:
        assert error.code == ErrorCode.ATTACHMENT_ACCESS_DENIED
    else:
        raise AssertionError("Deleted source still authorized another conversation's attachment")
    app.chat_service.delete_messages(
        conversation_id=saved.conversation_id, actor_user_id="u_alice",
        message_ids=[forwarded.message_id], for_everyone=True, request_id="5" * 32,
    )
    assert attached.attachment_id not in app.state.attachments
    if blob:
        assert not blob.exists(), "Unreferenced fixture blob was not removed"
    restored = ServerApplication(**storage)
    assert attached.attachment_id not in restored.state.attachments
    print("[ok] shared attachment survives source deletion/rollback; final reference removal is durable")


def snapshot_rollback(directory: Path) -> None:
    storage = {"db_file": str(directory / "snapshot.sqlite3")}
    app = ServerApplication(**storage)
    seed(app)
    save = app.state.save_runtime_state
    reached, release, snapshot_entered, snapshot_saved = (
        threading.Event(), threading.Event(), threading.Event(), threading.Event()
    )
    errors = []

    def controlled_save():
        if threading.current_thread().name == "owned-message-delete":
            reached.set()
            assert release.wait(5), "Owned failed-save barrier was not released"
            raise OSError("Owned deletion save failure")
        snapshot_entered.set()
        save()
        snapshot_saved.set()

    def deletion():
        try:
            app.chat_service.delete_messages(
                conversation_id=CONVERSATION, actor_user_id="u_alice",
                message_ids=["owned_1"], for_everyone=False, request_id="6" * 32,
            )
        except ServiceError as error:
            errors.append(error.code)

    with patch.object(app.state, "save_runtime_state", controlled_save):
        worker = threading.Thread(target=deletion, name="owned-message-delete")
        snapshot_worker = threading.Thread(target=app.state.save_runtime_state)
        worker.start()
        try:
            assert reached.wait(5), "Actual deletion did not enter the failed save"
            snapshot_worker.start()
            assert snapshot_entered.wait(5), "Concurrent snapshot did not enter persistence"
            assert not snapshot_saved.wait(.1), "Concurrent snapshot persisted an uncommitted deletion"
        finally:
            release.set()
            worker.join(5)
            if snapshot_worker.ident:
                snapshot_worker.join(5)
        assert not worker.is_alive() and not snapshot_worker.is_alive()
    assert errors == [ErrorCode.UNKNOWN] and snapshot_saved.is_set()
    restored = ServerApplication(**storage)
    assert "owned_1" in {message.message_id for message in restored.chat_service.sync_for_user("u_alice")[0].messages}
    assert FEATURE_KEY not in restored.state.account_features.get("u_alice", {})
    print("[ok] concurrent durable snapshot waits for failed deletion/view/receipt rollback")


def concurrent_account_update(**storage) -> None:
    # Exercise account-update serialization without unrelated status catalog assets.
    app = ServerApplication(**storage)
    seed(app)
    reached, release, deletion_done = threading.Event(), threading.Event(), threading.Event()
    local = threading.local()

    class PausingFeatures(dict):
        def get(self, key, default=None):
            value = super().get(key, default)
            if getattr(local, "updating", False) and not reached.is_set() and key == "u_alice":
                reached.set()
                assert release.wait(5), "Owned account-update barrier was not released"
            return value

    app.state.account_features = PausingFeatures(app.state.account_features)
    dispatch = app.dispatch

    def controlled(message, **options):
        local.updating = message.get("type") == MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST.value
        try:
            return dispatch(message, **options)
        finally:
            local.updating = False

    app.dispatch = controlled
    responses, failures = {}, []
    with local_server(app) as address, Peer(address) as editor, Peer(address) as deleter:
        login(editor, "alice", "feature-update")
        login(deleter, "alice", "feature-delete")

        def update():
            try:
                responses["update"] = editor.request(
                    MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST, {"story_title": "busy"},
                )
            except Exception as error:
                failures.append(type(error).__name__)

        def delete():
            try:
                responses["delete"] = deleter.request(REQUEST, payload(["owned_1"], False, "7" * 32))
            except Exception as error:
                failures.append(type(error).__name__)
            finally:
                deletion_done.set()

        editor_worker = threading.Thread(target=update)
        delete_worker = threading.Thread(target=delete)
        editor_worker.start()
        completed_before_release = False
        try:
            assert reached.wait(5), "Account update did not reach its read/modify boundary"
            delete_worker.start()
            completed_before_release = deletion_done.wait(.5)
        finally:
            release.set()
            editor_worker.join(5)
            if delete_worker.ident:
                delete_worker.join(5)
        assert not editor_worker.is_alive() and not delete_worker.is_alive() and not failures
        assert responses["update"]["type"] == "account_features_response"
        assert responses["delete"]["type"] == "message_delete_batch_response"
        retained = FEATURE_KEY in app.state.account_features["u_alice"]
        assert not completed_before_release and retained, (
            "Account update raced deletion: completed before release="
            f"{completed_before_release}, receipt retained={retained}"
        )
        assert app.state.account_features["u_alice"]["last_story_title"] == "busy"
        before_failure = copy.deepcopy(app.state.account_features["u_alice"])
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned account save failure")):
            failed = editor.request(MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST, {"story_title": "away"})
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert app.state.account_features["u_alice"] == before_failure
    restored = ServerApplication(**storage)
    assert FEATURE_KEY in restored.state.account_features["u_alice"]
    assert restored.state.account_features["u_alice"]["last_story_title"] == "busy"
    print("[ok] actual concurrent account update and deletion preserve both durable values")


def process_recovery(directory: Path) -> None:
    with process_server(directory) as (address, first_pid), Peer(address) as alice:
        login(alice, "alice", "process-first")
        identifier = send(alice, "process-owned hidden body")["message_id"]
        request = payload([identifier], False, "3" * 32)
        assert alice.request(REQUEST, request)["type"] == "message_delete_batch_response"
    with process_server(directory) as (address, second_pid), Peer(address) as alice, Peer(address) as bob:
        assert first_pid != second_pid
        login(alice, "alice", "process-second")
        login(bob, "bob", "process-other")
        assert identifier not in message_ids(snapshot(alice))
        assert identifier in message_ids(snapshot(bob))
        assert alice.request(REQUEST, request)["type"] == "message_delete_batch_response"
    print("[ok] separate Python service process restart retains private visibility and deletion receipt")


def typed(binary: Path, directory: Path, fault: str, **storage) -> None:
    app = ServerApplication(**(storage or {"db_file": str(directory / "service.sqlite3")}))
    seed(app)
    dispatch = app.dispatch
    attempts = []
    versions = []
    responses = []

    def observed(message, **options):
        response = dispatch(message, **options)
        if message.get("type") != REQUEST.value:
            return response
        attempts.append(message["payload"]["request_id"])
        versions.append(app.state.conversations[CONVERSATION].change_seq)
        responses.append((response.get("type"), response.get("payload", {}).get("code", "")))
        if fault not in ("basic", "drop") and len(attempts) == 1:
            body = response["payload"]
            if fault == "partial":
                body["deleted_message_ids"] = ["owned_1"]
            elif fault == "duplicate":
                body["deleted_message_ids"] = ["owned_1", "owned_1"]
            elif fault == "scope":
                body["for_everyone"] = True
            elif fault == "bool":
                body["for_everyone"] = "false"
            elif fault == "conversation":
                body["conversation_id"] = "wrong-owned-conversation"
            elif fault == "nonce":
                body["request_id"] = "0" * 32
            elif fault == "missing-nonce":
                body.pop("request_id")
        return response

    app.dispatch = observed
    dropped = threading.Event()
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        if fault == "drop":
            original = server.RequestHandlerClass

            class Stream:
                def __init__(self, stream):
                    self.stream = stream

                def write(self, frame):
                    response = json.loads(frame)
                    if (not dropped.is_set()
                            and response.get("type") == "message_delete_batch_response"):
                        dropped.set()
                        return len(frame)
                    return self.stream.write(frame)

                def __getattr__(self, name):
                    return getattr(self.stream, name)

            class Handler(original):
                def setup(self):
                    super().setup()
                    self.wfile = Stream(self.wfile)

            server.RequestHandlerClass = Handler
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            result = subprocess.run(
                [str(binary.resolve()), str(server.server_address[1]),
                 "basic" if fault == "basic" else "retry-drop" if fault == "drop" else "retry"],
                capture_output=True, text=True, timeout=30,
            )
            if result.returncode:
                print(result.stdout, result.stderr)
                print("Owned response types/error codes:", responses)
            assert result.returncode == 0, "Actual typed message deletion failed"
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), "Owned server failed to stop"
    if fault == "drop":
        assert dropped.is_set(), "Successful reply was not dropped after commit"
    if fault != "basic":
        assert len(attempts) == 2 and attempts[0] == attempts[1]
        assert versions[0] == versions[1], "Receipt retry mutated history again"
    else:
        assert len(attempts) == 3, "Invalid SDK selections reached the service"
    print("[ok] actual Qt-free SDK", fault)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    if args.binary and not args.binary.is_file():
        parser.error("--binary must be a built message_deletion_test executable")
    with tempfile.TemporaryDirectory(prefix="message-deletion-") as temporary:
        root = Path(temporary)
        for kind in ("json", "sqlite"):
            for check in (durable_visibility, atomic_permissions_and_rollback,
                          attachment_lifetime, concurrent_account_update):
                folder = root / kind / check.__name__
                folder.mkdir(parents=True)
                storage = ({"state_file": str(folder / "service.json")} if kind == "json"
                           else {"db_file": str(folder / "service.sqlite3")})
                storage["attachment_dir"] = str(folder / "blobs")
                check(**storage)
        malformed_and_receipt_bounds()
        snapshot_folder = root / "snapshot"
        snapshot_folder.mkdir()
        snapshot_rollback(snapshot_folder)
        process_folder = root / "process"
        process_folder.mkdir()
        process_recovery(process_folder)
        if args.binary:
            for fault in ("basic", "partial", "duplicate", "scope", "bool", "conversation", "nonce", "missing-nonce", "drop"):
                folder = root / ("typed-" + fault)
                folder.mkdir()
                typed(args.binary, folder, fault)
        else:
            print("[UNVERIFIED] C++ SDK checks require --binary; service checks above remain separate")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
