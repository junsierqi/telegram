"""Verify atomic group pin service messages through the real local TCP service."""
from __future__ import annotations

import sys
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Event
from typing import Any
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.group_policy import GroupPermission


def notify(peer: Peer, conversation: str, message: str, enabled: bool) -> dict[str, Any]:
    response = peer.request(MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
        "conversation_id": conversation, "message_id": message, "notify_members": enabled,
    })
    assert response["type"] == "message_pin_updated", response.get("payload")
    assert response["payload"]["pinned"] is True
    return response["payload"]


def send(peer: Peer, conversation: str, text: str, **options: Any) -> str:
    response = peer.request(MessageType.MESSAGE_SEND, {
        "conversation_id": conversation, "text": text, **options,
    })
    assert response["type"] == "message_deliver", response.get("payload")
    return response["payload"]["message_id"]


def pin_events(peer: Peer, conversation: str) -> list[dict[str, Any]]:
    result = snapshot(peer, conversation)
    assert result is not None
    return [message for message in result["messages"] if message.get("pin_action")]


def verify(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    for username in ("charlie", "david"):
        app.auth_service.register(username=username, password=username + "_pw",
                                  display_name=username.title(), device_id="group-pin-fixture-" + username)
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        alice, bob, charlie, mirror, outsider = [stack.enter_context(Peer(endpoint)) for _ in range(5)]
        for peer, username in ((alice, "alice"), (bob, "bob"), (charlie, "charlie"),
                               (mirror, "alice"), (outsider, "david")):
            peer.login(username)
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Group pin actions", "participant_user_ids": [bob.actor, charlie.actor],
        })
        assert created["type"] == "conversation_updated"
        conversation_id = created["payload"]["conversation_id"]
        target_id = send(bob, conversation_id, "The original target stays with Bob")
        locator = {"conversation_id": conversation_id, "message_id": target_id}
        before = snapshot(bob, conversation_id)
        assert before is not None
        notify(alice, conversation_id, target_id, False)
        first = pin_events(bob, conversation_id)
        assert len(first) == 1
        service = first[0]
        assert service["pin_action"] == {"message_id": target_id, "notify_members": False}
        assert service["sender_user_id"] == alice.actor and service["silent"] is True
        assert service["message_id"] != target_id and service["reply_to_message_id"] == target_id
        assert service["text"] == "Pinned a message"
        assert snapshot(bob, conversation_id)["unread_count"] == before["unread_count"] + 1
        for recipient in (charlie, mirror):
            assert pin_events(recipient, conversation_id)[0]["pin_action"] == service["pin_action"]
            assert any(frame["type"] == "message_deliver"
                       and frame["payload"]["message_id"] == service["message_id"] for frame in recipient.pending)
        ordered = [frame["type"] for frame in bob.pending
                   if (frame["type"] == "message_pin_updated" and frame["payload"]["message_id"] == target_id)
                   or (frame["type"] == "message_deliver" and frame["payload"]["message_id"] == service["message_id"])]
        assert ordered == ["message_pin_updated", "message_deliver"]
        delta = bob.request(MessageType.CONVERSATION_SYNC, {
            "cursors": {conversation_id: target_id}, "versions": {conversation_id: before["version"]},
        })
        changed = next(row for row in delta["payload"]["conversations"] if row["conversation_id"] == conversation_id)
        assert not changed["full_snapshot"]
        assert any(row["kind"] == "message_deliver" and row["pin_action"] == service["pin_action"]
                   for row in changed["changes"])
        page = bob.request(MessageType.CONVERSATION_SYNC, {"history_limits": {conversation_id: 1}})
        paged = next(row for row in page["payload"]["conversations"] if row["conversation_id"] == conversation_id)
        assert len(paged["messages"]) == 1 and paged["messages"][0]["pin_action"] == service["pin_action"]
        stored = app.state.conversations[conversation_id]
        sequence, count = stored.change_seq, len(stored.messages)
        notify(alice, conversation_id, target_id, True)
        assert stored.change_seq == sequence and len(stored.messages) == count
        assert alice.request(MessageType.MESSAGE_PIN, {**locator, "pinned": False})["type"] == "message_pin_updated"
        notify(alice, conversation_id, target_id, True)
        events = pin_events(bob, conversation_id)
        assert len(events) == 2 and not events[-1]["silent"]
        assert events[-1]["pin_action"] == {"message_id": target_id, "notify_members": True}
        export = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert export["type"] == "account_export_response"
        authored = next(row for row in export["payload"]["authored_messages"]
                        if row["message_id"] == service["message_id"])
        assert authored["pin_action"] == service["pin_action"]
        bob_export = bob.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert not any(row.get("pin_action") for row in bob_export["payload"]["authored_messages"])
        assert "authored_messages" not in app.account_lifecycle_service.archive_metadata(alice.actor)

        for malformed in ({}, {"notify_members": 1}, {"notify_members": None}, {"notify_members": "false"},
                          {"notify_members": True, "actor_user_id": bob.actor},
                          {"notify_members": True, "only_for_me": True},
                          {"notify_members": True, "pinned": True}):
            error(alice, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {**locator, **malformed}, "invalid_input_payload")
        error(alice, MessageType.MESSAGE_PIN, {**locator, "notify_members": True}, "invalid_input_payload")
        error(outsider, MessageType.MESSAGE_PIN_NOTIFY_REQUEST,
              {**locator, "notify_members": True}, "conversation_access_denied")
        private = send(alice, "conv_alice_bob", "Private scope remains separate")
        error(alice, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
            "conversation_id": "conv_alice_bob", "message_id": private, "notify_members": True,
        }, "invalid_input_payload")
        channel = alice.request(MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Channel scope remains separate",
        })["payload"]["conversation_id"]
        post = send(alice, channel, "Channel post")
        error(alice, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
            "conversation_id": channel, "message_id": post, "notify_members": True,
        }, "invalid_input_payload")
        policy = alice.request(MessageType.GROUP_POLICY_REQUEST, {"conversation_id": conversation_id})["payload"]
        assert alice.request(MessageType.GROUP_POLICY_REQUEST, {
            "conversation_id": conversation_id, "allowed": int(policy["allowed"] & ~GroupPermission.PIN),
            "slowmode_seconds": policy["slowmode_seconds"], "revision": policy["revision"],
        })["type"] == "group_policy_response"
        error(bob, MessageType.MESSAGE_PIN_NOTIFY_REQUEST,
              {**locator, "notify_members": True}, "conversation_permission_denied")
        action_target = {"conversation_id": conversation_id, "message_id": service["message_id"]}
        error(alice, MessageType.MESSAGE_PIN, action_target, "conversation_permission_denied")
        error(alice, MessageType.MESSAGE_EDIT, {**action_target, "text": "Forged service action"},
              "conversation_permission_denied")
        error(alice, MessageType.MESSAGE_REACTION, {**action_target, "emoji": "👍"},
              "conversation_permission_denied")
        error(alice, MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": conversation_id, "source_message_id": service["message_id"],
            "target_conversation_id": "conv_alice_bob",
        }, "conversation_permission_denied")

        failed_id = send(bob, conversation_id, "Rollback original target")
        hidden_history = bob.request(MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST, {
            "conversation_id": conversation_id, "remove_conversation": False, "for_everyone": False,
        })
        assert hidden_history["type"] == "conversation_history_updated"
        assert snapshot(bob, conversation_id)["messages"] == []
        archived = bob.request(MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST, {
            "conversation_id": conversation_id, "archived": True,
        })
        assert archived["type"] != "error"
        assert conversation_id in app.state.archived_conversations[bob.actor]
        preference_before = app.state.conversation_preference_versions.get((bob.actor, conversation_id))
        history_before = deepcopy(app.state.history_views[(bob.actor, conversation_id)])
        target = next(row for row in stored.messages if row["message_id"] == failed_id)
        previous = deepcopy(target)
        sequence, count, changes = stored.change_seq, len(stored.messages), deepcopy(stored.changes)
        staged, release, exporting = Event(), Event(), Event()
        save = app.state.save_runtime_state

        def fail_staged_save() -> None:
            if len(stored.messages) > count and stored.messages[-1].get("pin_action"):
                staged.set()
                assert release.wait(5), "Owned staged pin release was not signaled"
                raise OSError("Owned pin action save failure")
            save()

        def export_during_save() -> dict[str, Any]:
            exporting.set()
            return app.account_lifecycle_service.export(alice.actor)

        with (
            patch.object(app.state, "save_runtime_state", side_effect=fail_staged_save),
            ThreadPoolExecutor(max_workers=2) as pool,
        ):
            attempt = pool.submit(alice.request, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
                "conversation_id": conversation_id, "message_id": failed_id, "notify_members": True,
            })
            try:
                assert staged.wait(5)
                exporting_snapshot = pool.submit(export_during_save)
                assert exporting.wait(5) and not exporting_snapshot.done()
            finally:
                release.set()
            response = attempt.result(timeout=10)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            exported = exporting_snapshot.result(timeout=10)
        assert target == previous and len(stored.messages) == count
        assert stored.change_seq == sequence and stored.changes == changes
        assert app.state.history_views[(bob.actor, conversation_id)] == history_before
        assert conversation_id in app.state.archived_conversations[bob.actor]
        assert app.state.conversation_preference_versions.get((bob.actor, conversation_id)) == preference_before
        assert not any(row.get("pin_action", {}).get("message_id") == failed_id
                       for row in exported["authored_messages"])
        assert snapshot(bob, conversation_id)["messages"] == []
        assert not any(frame["type"] == "message_pin_updated" and frame["payload"]["message_id"] == failed_id
                       for frame in bob.pending)
        notify(alice, conversation_id, failed_id, True)
        reopened = snapshot(bob, conversation_id)
        assert reopened is not None
        assert not reopened["archived"]
        assert all(row["message_id"] != failed_id for row in reopened["messages"])
        assert any(row.get("pin_action", {}).get("message_id") == failed_id
                   for row in reopened["messages"] if row.get("pin_action"))

        concurrent_id = send(bob, conversation_id, "One event for concurrent confirmations")
        with ThreadPoolExecutor(max_workers=2) as pool:
            futures = [pool.submit(notify, peer, conversation_id, concurrent_id, True) for peer in (alice, mirror)]
            for future in futures:
                future.result(timeout=10)
        assert sum(row.get("pin_action", {}).get("message_id") == concurrent_id for row in stored.messages) == 1
        scheduled = send(alice, conversation_id, "Scheduled pin denied",
                         scheduled_at_ms=int(time.time() * 1000) + 3600000)
        error(alice, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
            "conversation_id": conversation_id, "message_id": scheduled, "notify_members": True,
        }, "unknown_message")
        hidden = send(alice, conversation_id, "Hidden target stays hidden")
        assert alice.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": conversation_id, "message_ids": [hidden],
            "for_everyone": False, "request_id": "a" * 32,
        })["type"] == "message_delete_batch_response"
        error(alice, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
            "conversation_id": conversation_id, "message_id": hidden, "notify_members": True,
        }, "unknown_message")
        deleted_id = send(alice, conversation_id, "Deleted target cannot generate a notification")
        assert alice.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": conversation_id, "message_id": deleted_id,
        })["type"] == "message_deleted"
        error(alice, MessageType.MESSAGE_PIN_NOTIFY_REQUEST, {
            "conversation_id": conversation_id, "message_id": deleted_id, "notify_members": True,
        }, "message_already_deleted")
        # Explicit stored corruption fixture must not become a regular,
        # editable message or a successful action snapshot.
        event_record = next(row for row in stored.messages if row["message_id"] == service["message_id"])
        original_action = event_record["pin_action"]
        event_record["pin_action"] = {"message_id": target_id, "notify_members": 1}
        try:
            error(alice, MessageType.MESSAGE_PIN, action_target, "unknown")
        finally:
            event_record["pin_action"] = original_action
            app.state.save_runtime_state()

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        events = pin_events(alice, conversation_id)
        assert len(events) == 4 and sum(not row["silent"] for row in events) == 3
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw", "two_fa_code": ""})
        assert deleted["type"] == "account_delete_response"
        after_delete = snapshot(bob, conversation_id)
        assert after_delete is not None
        for message in after_delete["messages"]:
            if message["message_id"] in {row["message_id"] for row in events}:
                assert message["deleted"] and message.get("pin_action") is None
    print("[ok] group pin notify/silent service history, rights, delta, mirror, atomic rollback/export, concurrency and reload")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="group-pin-notifications-") as temporary:
        verify({"state_file": str(Path(temporary) / "pins.json")})
        verify({"db_file": str(Path(temporary) / "pins.sqlite")})
