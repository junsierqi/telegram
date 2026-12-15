"""REQ-59 project-native-test: real grouped photo shortcuts and recipient data.

The existing independent-photo suite is reused with an explicit test-only route
selection; the service, upload, byte validation, transaction and transport run.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys
import subprocess
import tempfile
from uuid import uuid4
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from scripts import validate_template_photo_batch as batch
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.message_sends import optional_media_group_id
from server.server.protocol import MessageType


@contextmanager
def photo_routes(grouped: bool):
    original = batch.INIT, batch.COMPLETE
    batch.INIT = (MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST if grouped
                  else MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST)
    batch.COMPLETE = (MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST if grouped
                      else MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_COMPLETE_REQUEST)
    try:
        yield
    finally:
        batch.INIT, batch.COMPLETE = original


def sync(peer: Peer, **options) -> dict:
    response = peer.request(MessageType.CONVERSATION_SYNC,
                            {"conversation_ids": ["conv_alice_bob"], **options})
    assert response["type"] == "conversation_sync", response
    return next(item for item in response["payload"]["conversations"]
                if item["conversation_id"] == "conv_alice_bob")


def verify_groups(label: str, **storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        for count in [2, 10, 11, 20]:
            update = batch.mutation("grouped")
            key = "album." + uuid4().hex
            photos = [batch.PHOTOS[index % 2] for index in range(count)]
            before_rows = len(app.state.conversations["conv_alice_bob"].messages)
            before_snapshot = sync(bob)
            with photo_routes(True):
                saved = batch.upload_batch(alice, update, key, photos)
                replay = batch.upload_batch(alice, update, key, photos)
            expected_groups = count // 10 + int(count % 10 >= 2)
            groups = saved["uploaded_group_ids"]
            assert len(groups) == expected_groups and len(set(groups)) == expected_groups
            assert all(optional_media_group_id(identifier) for identifier in groups)
            assert replay["replayed"] and replay["uploaded_group_ids"] == groups
            assert replay["messages"] == saved["messages"] and saved["revision"] == 2
            for index, message in enumerate(saved["messages"]):
                wanted = "" if count % 10 == 1 and index == count - 1 else groups[index // 10]
                assert message.get("grouped_id", "") == wanted
                assert message["text"] == photos[index][2]
                assert message["formatting"] == photos[index][3]
            assert len(app.state.conversations["conv_alice_bob"].messages) == before_rows
            nonce = uuid4().hex
            payload = {"conversation_id": "conv_alice_bob", "id": update["id"],
                       "revision": 2, "send_key": nonce}
            sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, payload)
            assert sent["type"] == "quick_reply_send_response", sent
            delivered = sent["payload"]["messages"]
            public_groups = list(dict.fromkeys(message["grouped_id"] for message in delivered
                                               if message.get("grouped_id")))
            assert len(delivered) == count and len(public_groups) == expected_groups
            assert not set(groups).intersection(public_groups)
            for index, message in enumerate(delivered):
                wanted = "" if count % 10 == 1 and index == count - 1 else public_groups[index // 10]
                assert message.get("grouped_id", "") == wanted
                actual = bob.expect_delivery(message["message_id"])
                assert actual.get("grouped_id", "") == wanted
                assert actual["attachment_id"] == message["attachment_id"]
                assert actual["text"] == photos[index][2] and actual["formatting"] == photos[index][3]
                fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                      {"attachment_id": message["attachment_id"]})
                assert fetched["type"] == "attachment_fetch_response", fetched
                assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == photos[index][1]
            stored = deepcopy(app.state.conversations["conv_alice_bob"].messages)
            repeated = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, payload)
            assert repeated["payload"]["replayed"] and repeated["payload"]["messages"] == []
            assert app.state.conversations["conv_alice_bob"].messages == stored
            delta = sync(bob, cursors={"conv_alice_bob": before_snapshot["messages"][-1]["message_id"]},
                         versions={"conv_alice_bob": before_snapshot["version"]})
            by_id = {message["message_id"]: message for message in delta["messages"]}
            changes = {change["message_id"]: change for change in delta["changes"]
                       if change.get("message_id") in {item["message_id"] for item in delivered}}
            # The established atomic batch has one change marker and all message rows.
            assert len(changes) == 1 and delivered[0]["message_id"] in changes, delta
            for message in delivered:
                identifier = message["message_id"]
                assert by_id[identifier].get("grouped_id", "") == message.get("grouped_id", "")
                if identifier in changes:
                    assert changes[identifier].get("grouped_id", "") == message.get("grouped_id", "")
            print("[ok]", label, "actual album", count, "private/recipient/push/snapshot/delta/bytes/replay", flush=True)
            if count == 2:
                away = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST,
                    {"kind": "away"})["payload"]
                rule = {**away["rule"], "enabled": True, "template_id": update["id"],
                    "all_except": False, "include_users": [bob.actor],
                    "offline_only": False, "schedule": "always"}
                configured = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST,
                    {"kind": "away", "revision": away["revision"], "rule": rule})
                assert configured["type"] == "business_automation_response", configured
                conversation = app.state.conversations["conv_alice_bob"]
                before_auto = len(conversation.messages)
                incoming = bob.request(MessageType.MESSAGE_SEND,
                    {"conversation_id": "conv_alice_bob", "text": "Actual grouped automatic response"})
                assert incoming["type"] == "message_deliver", incoming
                automatic = conversation.messages[before_auto + 1:]
                assert len(automatic) == count
                auto_group = automatic[0].get("grouped_id", "")
                assert auto_group and auto_group not in groups + public_groups
                for index, message in enumerate(automatic):
                    assert message["business_reply"] == "away" and message["grouped_id"] == auto_group
                    actual = bob.expect_delivery(message["message_id"])
                    assert actual["grouped_id"] == auto_group and actual["text"] == photos[index][2]
                    assert actual["attachment_id"] not in {item["attachment_id"] for item in delivered}
                    fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                        {"attachment_id": actual["attachment_id"]})
                    assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == photos[index][1]
                disabled = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST,
                    {"kind": "away", "revision": configured["payload"]["revision"],
                     "rule": {**rule, "enabled": False}})
                assert disabled["type"] == "business_automation_response", disabled
                print("[ok]", label, "actual automatic recipient group/push/owned bytes/fresh identity", flush=True)
                with photo_routes(False):
                    independent = batch.upload_batch(alice, {"id": update["id"], "operation": "append", "revision": 2},
                                                     "independent." + uuid4().hex)
                assert independent["revision"] == 3 and len(independent["messages"]) == 4
                assert [message.get("grouped_id", "") for message in independent["messages"]] == [groups[0], groups[0], "", ""]
                first = independent["messages"][0]
                edit = {"id": update["id"], "operation": "edit", "revision": 3,
                        "message_id": first["id"], "photo_id": first["photo"]["id"], "text": "Edited"}
                edited = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, edit)
                assert edited["type"] == "quick_reply_response", edited
                assert edited["payload"]["messages"][0]["grouped_id"] == groups[0]
                before_features = deepcopy(app.state.account_features)
                denied = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {**edit, "revision": 4, "photo_id": ""})
                assert denied["type"] == "error" and app.state.account_features == before_features
                removed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {"id": update["id"],
                    "operation": "remove", "revision": 4, "message_id": first["id"]})
                assert removed["type"] == "quick_reply_response", removed
                with photo_routes(True):
                    current = batch.upload_batch(alice, update, key, photos)
                assert current["replayed"] and current["revision"] == 5
                assert len(current["messages"]) == 3 and current["uploaded_group_ids"] == groups
                single = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, {**payload, "revision": 5, "send_key": uuid4().hex})
                assert single["type"] == "quick_reply_send_response", single
                assert all(not message.get("grouped_id") for message in single["payload"]["messages"])
                print("[ok]", label, "group caption/remove/current replay/independent append/single-member copy", flush=True)
    if storage:
        restored = ServerApplication(**storage)
        assert restored.state.account_features == app.state.account_features
        assert restored.state.conversations["conv_alice_bob"].messages == app.state.conversations["conv_alice_bob"].messages
    print("[ok]", label, "exact grouped data and recipient reconstruction", flush=True)


def verify_route_binding() -> None:
    app = ServerApplication()
    app.state.account_features["u_alice"] = {"premium": True}
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        for grouped in [True, False]:
            update, key = batch.mutation("route_binding"), uuid4().hex
            before = deepcopy(app.state.account_features)
            with photo_routes(grouped):
                upload = batch.prepare_batch(owner, update, key)
            with photo_routes(not grouped):
                batch.rejection(batch.complete_batch(owner, upload, key), "unknown_upload")
            assert app.state.account_features == before
            assert upload in app.attachment_uploads.sessions
            with photo_routes(grouped):
                saved = batch.complete_batch(owner, upload, key)
            assert saved["type"] == "quick_reply_response", saved
            before = deepcopy(app.state.account_features)
            with photo_routes(not grouped):
                conflict = owner.request(batch.INIT, batch.batch_upload_payload(update, key))
            batch.rejection(conflict, "quick_reply_conflict")
            assert app.state.account_features == before
            if grouped:
                receipt = app.state.account_features[owner.actor]["quick_reply_upload_receipts"][key]
                original = deepcopy(receipt["group_ids"])
                for invalid in [[], ["bad"], [None], original + original]:
                    receipt["group_ids"] = invalid
                    malformed = deepcopy(app.state.account_features)
                    with photo_routes(True):
                        rejected = owner.request(batch.INIT, batch.batch_upload_payload(update, key))
                    assert rejected["type"] == "error", rejected
                    assert app.state.account_features == malformed
                receipt["group_ids"] = original
        print("[ok] dedicated album/independent purpose binding, key separation, corrupt group receipts", flush=True)


def verify_sdk(binary: Path, evidence: Path) -> None:
    """Real SDK route plus witnessed malformed-wire fixtures and a positive control."""
    evidence.mkdir(parents=True, exist_ok=False)
    paths = []
    for filename, content, _, _ in batch.PHOTOS:
        path = evidence / filename
        path.write_bytes(content)
        paths.append(str(path.resolve()))

    def run(endpoint: tuple, mode: str, name: str) -> None:
        result = subprocess.run([str(binary.resolve()), str(endpoint[1]), mode, *paths],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
        (evidence / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (name, result.stdout[-1000:], result.stderr[-1500:])

    app = ServerApplication()
    app.state.account_features["u_alice"] = {"premium": True}
    with local_server(app) as endpoint:
        run(endpoint, "read", "actual-read")
    app = ServerApplication()
    app.state.account_features["u_alice"] = {"premium": True}
    dispatch = app.dispatch
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        operations = []

        def observe(message: dict, **options) -> dict:
            operations.append(message.get("type"))
            return dispatch(message, **options)

        with patch.object(app, "dispatch", side_effect=observe):
            run(endpoint, "invalid-input", "invalid-input")
        assert not any("upload" in operation for operation in operations)
        update = {"id": "local:30500000-0000-4000-8000-000000000077",
            "operation": "create", "revision": 1, "name": "sdk_photo_album"}
        with photo_routes(True):
            body = batch.upload_batch(owner, update, "sdk.photo.album.create")
        # This succeeds with the exact same executable, caller inputs and store
        # used below. A request conflict cannot masquerade as schema rejection.
        run(endpoint, "valid-upload", "unmodified-positive-control")
        before = deepcopy(app.state.account_features)
        variations = []

        def add(name: str, edit) -> None:
            value = deepcopy(body)
            edit(value)
            variations.append((name, value))

        for key in ["uploaded_group_ids", "id", "revision", "premium", "deleted", "messages",
                    "upload_request_id", "uploaded_photo_ids", "replayed"]:
            add("missing-" + key, lambda value, key=key: value.pop(key))
        for key, value in [("premium", 1), ("deleted", True), ("replayed", "false"),
                           ("id", "foreign"), ("revision", 3), ("upload_request_id", "other"),
                           ("uploaded_photo_ids", []), ("uploaded_photo_ids", ["bad", "bad"])]:
            add("field-" + key + str(value), lambda result, key=key, value=value: result.__setitem__(key, value))
        add("missing-member-group", lambda value: value["messages"][0].pop("grouped_id"))
        for name, value in [("null", None), ("invalid", "invalid"),
                            ("mismatched", "media_group_" + "a" * 32)]:
            add(name + "-member-group", lambda result, value=value: result["messages"][0].__setitem__("grouped_id", value))
        for name, value in [("null", None), ("empty", []), ("invalid", ["invalid"])]:
            add(name + "-group-receipt", lambda result, value=value: result.__setitem__("uploaded_group_ids", value))
        add("duplicate-group-receipt", lambda value: value["uploaded_group_ids"].append(value["uploaded_group_ids"][0]))
        add("duplicate-receipt", lambda value: value["uploaded_photo_ids"].__setitem__(1, value["uploaded_photo_ids"][0]))
        add("reverse-receipt", lambda value: value["uploaded_photo_ids"].reverse())
        add("reverse-messages", lambda value: value["messages"].reverse())
        add("scalar-receipt", lambda value: value.__setitem__("uploaded_photo_id", value["uploaded_photo_ids"][0]))
        add("extra-message", lambda value: value["messages"].append(deepcopy(value["messages"][0])))
        for key in ["id", "attachment_id", "filename", "mime_type", "size_bytes", "sha256", "width", "height"]:
            add("photo-missing-" + key, lambda value, key=key: value["messages"][0]["photo"].pop(key))
        for case_index, (key, value) in enumerate([
                ("filename", "other.png"), ("mime_type", "image/jpeg"),
                ("attachment_id", "foreign"), ("size_bytes", False),
                ("size_bytes", 1), ("sha256", "x" * 64), ("width", 0)]):
            add("photo-field-" + key + "-" + str(case_index),
                lambda result, key=key, value=value: result["messages"][0]["photo"].__setitem__(key, value))
        add("wrong-caption", lambda value: value["messages"][0].__setitem__("text", "Wrong"))
        add("bad-format-array", lambda value: value["messages"][0]["formatting"].__setitem__("spans", "bad"))
        add("dropped-format", lambda value: value["messages"][0]["formatting"].__setitem__("spans", []))
        witnessed = []
        for name, value in variations:
            injected = []

            def malformed(message: dict, **options) -> dict:
                result = deepcopy(dispatch(message, **options))
                if message.get("type") == "quick_reply_photo_album_upload_complete_request":
                    assert result["type"] == "quick_reply_response", result
                    assert result["payload"]["replayed"] is True
                    injected.append(name)
                    result["payload"] = deepcopy(value)
                return result

            with patch.object(app, "dispatch", side_effect=malformed):
                run(endpoint, "invalid-upload", name)
            assert injected == [name], (name, injected)
            assert app.state.account_features == before
            witnessed.append(name)
        assert len(witnessed) == len(set(witnessed)) == 48
        sent = owner.request(MessageType.QUICK_REPLY_SEND_REQUEST, {
            "conversation_id": "conv_alice_bob", "id": update["id"], "revision": 2,
            "send_key": "30500000000000000000000000000099"})
        assert sent["type"] == "quick_reply_send_response", sent
        run(endpoint, "valid-public", "unmodified-public-control")
        snapshot = sync(owner)
        photos = [item for item in snapshot["messages"] if item.get("grouped_id")]
        assert len(photos) == 2
        snapshots = []
        for name, identifier in [("null", None), ("number", 1), ("invalid", "invalid")]:
            value = deepcopy(snapshot)
            next(item for item in value["messages"] if item.get("grouped_id"))["grouped_id"] = identifier
            snapshots.append((name + "-public-group", value))
        for field, value in [("mime_type", "text/plain"), ("attachment_id", "")]:
            malformed_peer = deepcopy(snapshot)
            next(item for item in malformed_peer["messages"] if item.get("grouped_id"))[field] = value
            snapshots.append(("public-" + field, malformed_peer))
        oversized = deepcopy(snapshot)
        oversized["messages"] = []
        for index in range(11):
            message = deepcopy(photos[index % 2])
            message["message_id"] = "owned-public-" + str(index)
            oversized["messages"].append(message)
        snapshots.append(("oversized-public-group", oversized))
        noncontiguous = deepcopy(snapshot)
        gap = {**deepcopy(photos[0]), "message_id": "owned-gap", "grouped_id": ""}
        noncontiguous["messages"] = [photos[0], gap, photos[1]]
        snapshots.append(("noncontiguous-public-group", noncontiguous))
        public_witnessed = []
        for name, value in snapshots:
            injected = []

            def malformed_sync(message: dict, **options) -> dict:
                result = deepcopy(dispatch(message, **options))
                if message.get("type") == "conversation_sync":
                    assert result["type"] == "conversation_sync", result
                    result["payload"]["conversations"] = [deepcopy(value)]
                    injected.append(name)
                return result

            with patch.object(app, "dispatch", side_effect=malformed_sync):
                run(endpoint, "invalid-sync", name)
            assert injected == [name], (name, injected)
            public_witnessed.append(name)
        injected = []

        def malformed_send(message: dict, **options) -> dict:
            result = deepcopy(dispatch(message, **options))
            if message.get("type") == "message_send":
                assert result["type"] == "message_deliver", result
                result["payload"]["grouped_id"] = photos[0]["grouped_id"]
                injected.append("nonphoto-send")
            return result

        with patch.object(app, "dispatch", side_effect=malformed_send):
            run(endpoint, "invalid-send", "nonphoto-send")
        assert injected == ["nonphoto-send"]
        public_witnessed.append("nonphoto-send")
        assert not app.attachment_uploads.sessions
    proof = {"verified": True, "unmodified_positive_control": True, "unmodified_public_control": True,
        "completion_injections": witnessed, "public_group_injections": public_witnessed,
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "boundary": "Actual SDK/service calls; malformed payload replacement and owned PNG/Premium are explicit fixtures."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] real SDK immutable upload/replay/append/edit/remove/copy/delete and valid replay control", flush=True)
    print("[ok] witnessed", len(witnessed), "bad completion payloads and", len(public_witnessed), "public group payloads rejected", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--sdk", type=Path)
    args = parser.parse_args()
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=False)
    verify_route_binding()
    with tempfile.TemporaryDirectory(prefix="template-photo-albums-") as directory:
        root = Path(directory)
        modes = [("memory", {}), ("json", {"state_file": str(root / "groups.json")}),
                 ("sqlite-blob", {"db_file": str(root / "groups.sqlite3"), "attachment_dir": str(root / "groups-blobs")})]
        for label, storage in modes:
            verify_groups(label, **storage)
        with photo_routes(True):
            batch.verify()
            batch.verify(state_file=str(root / "base.json"))
            batch.verify(db_file=str(root / "base.sqlite3"), attachment_dir=str(root / "base-blobs"))
            batch.verify_lost_ack()
            batch.verify_lost_ack(state_file=str(root / "lost.json"))
            batch.verify_lost_ack(db_file=str(root / "lost.sqlite3"), attachment_dir=str(root / "lost-blobs"))
        if args.sdk:
            verify_sdk(args.sdk.resolve(), (args.evidence_dir or root) / "sdk")
    if args.evidence_dir:
        (args.evidence_dir / "proof.json").write_text(json.dumps({"verified": True,
            "real_product_path": True, "group_counts": [2, 10, 11, 20],
            "legacy_atomic_suite_reused_with_explicit_album_routes": True}, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
