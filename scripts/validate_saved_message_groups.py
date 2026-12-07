"""Real owner-scoped Saved grouping, persistence and optional compiled SDK checks."""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType

GROUPS = "saved_messages_groups_request"
HISTORY = "saved_messages_group_history_request"
PRIVATE_FIELDS = ("saved_source_conversation_id", "saved_source_message_id")


def call(peer: Peer, operation: str, payload: dict | None = None, **identity) -> dict:
    return peer.request(SimpleNamespace(value=str(operation)), payload or {}, **identity)


def expect(peer: Peer, operation: str, payload: dict, wanted: str) -> dict:
    result = call(peer, operation, payload)
    assert result["type"] == wanted, (operation, result["type"], result.get("payload", {}).get("code"))
    assert not any(name in json.dumps(result) for name in PRIVATE_FIELDS), "Private source escaped public projection"
    return result["payload"]


def denied(peer: Peer, operation: str, payload: dict, code: str) -> None:
    result = call(peer, operation, payload)
    assert result["type"] == "error" and result["payload"]["code"] == code, (operation, code, result)


def send(peer: Peer, conversation: str, text: str, **options) -> dict:
    return expect(peer, MessageType.MESSAGE_SEND, {"conversation_id": conversation, "text": text, **options}, "message_deliver")


def forward(peer: Peer, source: str, message_id: str, destination: str) -> dict:
    return expect(peer, MessageType.MESSAGE_FORWARD, {"source_conversation_id": source,
        "source_message_id": message_id, "target_conversation_id": destination}, "message_deliver")


def legacy(app: ServerApplication, conversation: str, message_id: str) -> None:
    # Owned pre-upgrade records have original attribution but no actual saved-from metadata.
    with app.state.persistence_guard():
        message = next(item for item in app.state.conversations[conversation].messages if item["message_id"] == message_id)
        for key in PRIVATE_FIELDS:
            message.pop(key, None)
        app.state.save_runtime_state()


def all_groups(peer: Peer) -> tuple[str, list[dict], int]:
    before = ""
    rows = []
    revision = None
    while True:
        page = expect(peer, GROUPS, {"before": before, "limit": 2}, "saved_messages_groups_response")
        assert type(page["version"]) is int and page["version"] >= 0
        assert revision is None or revision == page["version"], "Quiet group list changed revision"
        revision = page["version"]
        rows.extend(page["groups"])
        assert len({row["group_id"] for row in rows}) == len(rows), "Group list pagination duplicated a row"
        cursor = page["next_before"]
        assert not cursor or cursor != before
        if not cursor:
            return page["conversation_id"], rows, revision
        before = cursor


def group_history(peer: Peer, group_id: str, own: str) -> set[str]:
    before = ""
    delivered = set()
    while True:
        page = expect(peer, HISTORY, {"group_id": group_id, "before_message_id": before, "limit": 2},
                      "saved_messages_group_history_response")
        assert page["group_id"] == page["group"]["group_id"] == group_id
        conversation = page["conversation"]
        assert conversation["conversation_id"] == own and conversation["participant_user_ids"] == [peer.actor]
        assert conversation["full_snapshot"] is False, "A selected group became normal full synchronization"
        for message in conversation["messages"]:
            assert not message["deleted"] and not message["scheduled"] and message["sender_user_id"] == peer.actor
            assert message["message_id"] not in delivered
            delivered.add(message["message_id"])
        cursor = conversation["next_before_message_id"]
        assert conversation["has_more"] == bool(cursor)
        assert not cursor or cursor != before
        if not cursor:
            return delivered
        before = cursor


def sdk_run(binary: Path, endpoint: tuple, manifest: Path, mode: str, count: int, evidence: Path) -> None:
    result = subprocess.run([str(binary.resolve()), str(endpoint[0]), str(endpoint[1]), "carol", "carol_pw",
        str(manifest), mode, str(count)], capture_output=True, text=True, encoding="utf-8", errors="replace",
        timeout=180, check=False)
    (evidence / (mode + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, result.stdout + result.stderr


def malformed_sdk(app: ServerApplication, endpoint: tuple, binary: Path, manifest: Path, evidence: Path) -> None:
    group_cases = ["actor", "session", "type", "missing-groups", "groups-object", "duplicate", "missing-id",
        "unknown-kind", "title-bool", "count-bool", "count-zero", "count-fraction", "last-foreign", "last-deleted",
        "last-scheduled", "last-date-bool", "last-id-missing", "last-text-null", "invalid-open", "next-array",
        "empty-with-cursor", "store-bool", "no-store", "version-bool"]
    history_cases = ["actor", "session", "type", "selector", "group-selector", "participants", "full-snapshot",
        "messages-object", "duplicate", "deleted", "scheduled", "foreign-sender", "next-inconsistent",
        "more-bool", "store-bool", "missing-group", "small-count"]
    original = app.dispatch
    for mode, cases in (("bad-groups", group_cases), ("bad-history", history_cases)):
        observed = []
        operation = GROUPS if mode == "bad-groups" else HISTORY

        def dispatch(message, operation=operation, observed=observed, cases=cases,
                     mode=mode, **options):
            response = original(message, **options)
            if message["type"] != operation:
                return response
            assert len(observed) < len(cases) and response["type"] != "error"
            case = cases[len(observed)]
            observed.append(case)
            response = deepcopy(response)
            body = response["payload"]
            if case == "actor":
                response["actor_user_id"] = "u_other_fixture"
            elif case == "session":
                response["session_id"] = "other_fixture_session"
            elif case == "type":
                response["type"] = "conversation_sync_response"
            elif mode == "bad-groups":
                rows = body["groups"]
                row = rows[0]
                if case == "missing-groups": body.pop("groups")
                elif case == "groups-object": body["groups"] = {}
                elif case == "duplicate": rows[1] = deepcopy(row)
                elif case == "missing-id": row.pop("group_id")
                elif case == "unknown-kind": row["kind"] = "invented"
                elif case == "title-bool": row["title"] = False
                elif case == "count-bool": row["message_count"] = True
                elif case == "count-zero": row["message_count"] = 0
                elif case == "count-fraction": row["message_count"] = 1.5
                elif case == "last-foreign": row["last_message"]["sender_user_id"] = "u_other_fixture"
                elif case == "last-deleted": row["last_message"]["deleted"] = True
                elif case == "last-scheduled": row["last_message"]["scheduled"] = True
                elif case == "last-date-bool": row["last_message"]["created_at_ms"] = True
                elif case == "last-id-missing": row["last_message"].pop("message_id")
                elif case == "last-text-null": row["last_message"]["text"] = None
                elif case == "invalid-open": row.update(source_conversation_id="", can_open_source=True)
                elif case == "next-array": body["next_before"] = []
                elif case == "empty-with-cursor": body.update(groups=[], next_before="not-empty")
                elif case == "store-bool": body["conversation_id"] = False
                elif case == "no-store": body["conversation_id"] = ""
                elif case == "version-bool": body["version"] = True
                else: raise AssertionError(case)
            else:
                conversation = body["conversation"]
                rows = conversation["messages"]
                if case == "selector": body["group_id"] = "different_owned_selector"
                elif case == "group-selector": body["group"]["group_id"] = "different_owned_selector"
                elif case == "participants": conversation["participant_user_ids"] = ["u_other_fixture"]
                elif case == "full-snapshot": conversation["full_snapshot"] = True
                elif case == "messages-object": conversation["messages"] = {}
                elif case == "duplicate": rows[1] = deepcopy(rows[0])
                elif case == "deleted": rows[0]["deleted"] = True
                elif case == "scheduled": rows[0]["scheduled"] = True
                elif case == "foreign-sender": rows[0]["sender_user_id"] = "u_other_fixture"
                elif case == "next-inconsistent": conversation.update(has_more=False, next_before_message_id="wrong")
                elif case == "more-bool": conversation["has_more"] = 1
                elif case == "store-bool": conversation["conversation_id"] = False
                elif case == "missing-group": body.pop("group")
                elif case == "small-count": body["group"]["message_count"] = 1
                else: raise AssertionError(case)
            return response

        with patch.object(app, "dispatch", side_effect=dispatch):
            sdk_run(binary, endpoint, manifest, mode, len(cases), evidence)
        assert observed == cases
        print("[ok] actual compiled SDK", mode, len(cases), "malformed response fixtures")


def verify(storage: dict, sdk: Path | None, evidence: Path, *, malformed: bool = False) -> None:
    evidence.mkdir(parents=True, exist_ok=False)
    app = ServerApplication(**storage)
    seed_users(app)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as carol:
        alice.login("alice")
        bob.login("bob")
        carol.login("carol")
        before = set(app.state.conversations)
        assert all_groups(carol) == ("", [], 0)
        assert set(app.state.conversations) == before, "Read-only groups created a conversation"
        own = open_chat(carol, carol.actor)["conversation_id"]
        bc = open_chat(bob, carol.actor)["conversation_id"]
        note = send(carol, own, "My own note")
        send(carol, own, "Future reminder stays outside groups", scheduled_at_ms=9_000_000_000_000)
        deleted = send(carol, own, "Deleted copy stays outside groups")
        expect(carol, MessageType.MESSAGE_DELETE, {"conversation_id": own, "message_id": deleted["message_id"]}, "message_deleted")
        original = send(alice, "conv_alice_bob", "Original public author")
        onward = forward(bob, "conv_alice_bob", original["message_id"], bc)
        saved = forward(carol, bc, onward["message_id"], own)
        repeated = forward(carol, own, saved["message_id"], own)
        attachment = expect(bob, MessageType.MESSAGE_SEND_ATTACHMENT, {"conversation_id": bc, "filename": "Saved.txt",
            "mime_type": "text/plain", "size_bytes": 1, "content_b64": "YQ=="}, "message_deliver")
        attached = forward(carol, bc, attachment["message_id"], own)
        author = forward(carol, bc, onward["message_id"], own)
        legacy(app, own, author["message_id"])
        expect(alice, MessageType.FORWARD_PRIVACY_UPDATE_REQUEST, {"revision": 0, "audience": "nobody"}, "forward_privacy_response")
        hidden = forward(carol, bc, onward["message_id"], own)
        legacy(app, own, hidden["message_id"])
        created = expect(bob, MessageType.CONVERSATION_CREATE, {"peer_kind": "group", "title": "Private source",
            "participant_user_ids": [bob.actor, carol.actor]}, "conversation_updated")
        source_id = created["conversation_id"]
        source_message = send(bob, source_id, "Retained copy after leaving")
        unavailable = forward(carol, source_id, source_message["message_id"], own)
        expect(carol, MessageType.CONVERSATION_LEAVE_REQUEST, {"conversation_id": source_id, "confirmed": True}, "conversation_updated")
        with app.state.persistence_guard():
            app.state.conversations[source_id].title = "Private future title must stay hidden"
            app.state.save_runtime_state()

        expected_sets = {frozenset([note["message_id"]]): "notes",
            frozenset([saved["message_id"], repeated["message_id"], attached["message_id"]]): "chat",
            frozenset([author["message_id"]]): "author", frozenset([hidden["message_id"]]): "hidden_author",
            frozenset([unavailable["message_id"]]): "chat"}
        returned_own, groups, version = all_groups(carol)
        assert returned_own == own and len(groups) == len(expected_sets)
        manifest_groups = []
        probe = ""
        for group in groups:
            found = frozenset(group_history(carol, group["group_id"], own))
            assert found in expected_sets and group["kind"] == expected_sets[found]
            assert group["message_count"] == len(found) and group["last_message"]["message_id"] in found
            if group["kind"] == "notes": assert group["title"] == "My Notes"
            if group["kind"] == "author": assert group["title"] == "Alice" and not group["source_conversation_id"]
            if group["kind"] == "hidden_author": assert group["title"] == "Hidden Author" and not group["peer_user_id"]
            if unavailable["message_id"] in found:
                assert group["title"] == "Unavailable chat" and not group["can_open_source"] and not group["source_conversation_id"]
            if len(found) > 1:
                probe = group["group_id"]
                assert group["source_conversation_id"] == bc and group["can_open_source"] and group["title"] == "Bob"
            manifest_groups.append({**group, "message_ids": sorted(found)})
        assert "Private future title" not in json.dumps(groups)
        denied(carol, MessageType.MESSAGE_FORWARD, {"source_conversation_id": "conv_alice_bob",
            "source_message_id": original["message_id"], "target_conversation_id": own}, "conversation_access_denied")
        for limit in (False, 0, -1, 101, "2", None, 1.5):
            denied(carol, GROUPS, {"limit": limit}, "invalid_input_payload")
            denied(carol, HISTORY, {"group_id": probe, "limit": limit}, "invalid_input_payload")
        for cursor in (False, [], "not-base64", "x" * 513):
            denied(carol, GROUPS, {"before": cursor}, "invalid_input_payload")
        denied(carol, HISTORY, {"group_id": probe, "before_message_id": note["message_id"]}, "invalid_input_payload")
        forged = call(carol, GROUPS, {}, actor=bob.actor)
        assert forged["type"] == "error" and forged["payload"]["code"] == "session_actor_mismatch"
        bob_own = open_chat(bob, bob.actor)["conversation_id"]
        send(bob, bob_own, "Other owner's note")
        forward(bob, "conv_alice_bob", original["message_id"], bob_own)
        foreign = expect(bob, GROUPS, {"limit": 1}, "saved_messages_groups_response")
        assert foreign["next_before"]
        denied(carol, GROUPS, {"before": foreign["next_before"]}, "invalid_input_payload")
        denied(bob, HISTORY, {"group_id": probe}, "unknown_message")
        denied(carol, HISTORY, {"group_id": foreign["groups"][0]["group_id"]}, "unknown_message")
        manifest = {"conversation_id": own, "groups": manifest_groups, "probe_group_id": probe,
                    "foreign_group_id": foreign["groups"][0]["group_id"]}
        manifest_file = evidence / "sdk-input.json"
        manifest_file.write_text(json.dumps(manifest), encoding="utf-8")
        if sdk:
            sdk_run(sdk, endpoint, manifest_file, "normal", 1, evidence)
            if malformed:
                malformed_sdk(app, endpoint, sdk, manifest_file, evidence)
        stable_ids = {row["group_id"] for row in groups}

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as carol:
        carol.login("carol")
        assert all_groups(carol)[0] == own and {row["group_id"] for row in all_groups(carol)[1]} == stable_ids
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("Owned Saved clearing failure")):
            denied(carol, MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST, {"conversation_id": own}, "unknown")
        assert {row["group_id"] for row in all_groups(carol)[1]} == stable_ids
        expect(carol, MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST, {"conversation_id": own}, "saved_messages_history_updated")
        page = expect(carol, GROUPS, {}, "saved_messages_groups_response")
        assert page["conversation_id"] == own and not page["groups"] and page["version"] > version
        denied(carol, HISTORY, {"group_id": probe}, "unknown_message")
        expect(carol, MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST,
               {"conversation_id": own, "remove_conversation": True}, "saved_messages_history_updated")
        assert all_groups(carol) == ("", [], 0)
        reopened = open_chat(carol, carol.actor)["conversation_id"]
        assert reopened != own and all_groups(carol)[1] == []
        denied(carol, HISTORY, {"group_id": probe}, "unknown_message")
        assert snapshot(carol, reopened) is not None


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk-exe", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="saved-message-groups-") as directory:
        root = args.evidence_dir.resolve() if args.evidence_dir else Path(directory) / "evidence"
        root.mkdir(parents=True, exist_ok=True)
        for label, storage in (("json", {"state_file": str(root / "service.json")}),
                               ("sqlite", {"db_file": str(root / "service.sqlite3")})):
            assert not Path(next(iter(storage.values()))).exists(), "Use fresh evidence; preserve earlier data"
            verify(storage, args.sdk_exe, root / label, malformed=label == "sqlite")
            print("[ok]", label, "real Saved groups/history/owner/privacy/paging/cleanup/rollback/restart")
        if args.sdk_exe:
            (root / "sdk-verification.json").write_text(json.dumps({"sdk_sha256": hashlib.sha256(args.sdk_exe.read_bytes()).hexdigest(),
                "actual_storage_runs": 2, "malformed_groups": 24, "malformed_histories": 17,
                "boundary": "Actual compiled Qt-free SDK/real TCP service,41 malformed response fixtures after real domain dispatch; no fake grouping grant."}, indent=2) + "\n")


if __name__ == "__main__":
    main()
