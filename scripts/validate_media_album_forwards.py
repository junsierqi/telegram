"""Owned ordinary media-reference forwarding over real TCP and durable services.

Generated PNGs/hash-bound MP4, explicit save/late-rights/ACK/capability/receipt
faults are fixtures. No external account or simulated successful service is used.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_chat_photo_album_forwards import request
from scripts.validate_chat_photo_albums import PHOTOS, send as send_photos
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_media_album_uploads import complete, parts, payload
from scripts.validate_scheduled_photo_album_forward import expect, photo_bytes
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType
from server.server.services.group_policy import GroupPermission
from server.server.state import ConversationRecord

FORWARD = MessageType.MEDIA_ALBUM_FORWARD_REQUEST
RESPONSE = "media_album_forward_response"
PEER = "conv_alice_bob"


@contextmanager
def owned_directory(evidence: Path, label: str):
    with tempfile.TemporaryDirectory(prefix="owned-media-forward-") as temporary:
        directory = Path(temporary)
        try:
            yield directory
        except BaseException:
            # Nested service contexts have stopped before this copy. Preserve
            # the owned post-stop files, without claiming pre-timeout DB bytes.
            shutil.copytree(directory, evidence / (label + "-owned-failure-state"))
            raise


def send_source(peer: Peer, key: str, members: list[dict], conversation_id: str) -> dict:
    data = payload(key, members)
    data["conversation_id"] = conversation_id
    prepared = expect(peer, MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST, data,
                      "attachment_upload_init_response")
    send_upload_chunks(peer, prepared["upload_id"], key,
                       b"".join(member["body"] for member in members), 65536)
    result = complete(peer, prepared["upload_id"], key)
    assert result["type"] == "media_album_send_response", result
    return result["payload"]


def forward(peer: Peer, data: dict) -> dict:
    return expect(peer, FORWARD, data, RESPONSE)


def denied(peer: Peer, data: dict, code: ErrorCode) -> None:
    response = peer.request(FORWARD, data)
    assert response["type"] == "error" and response["payload"]["code"] == code.value, response


def api_checks(evidence: Path) -> list[dict]:
    records = []
    for backend in ("json", "sqlite"):
        with owned_directory(evidence, "api-" + backend) as directory:
            storage = {"state_file" if backend == "json" else "db_file": str(directory / "state"),
                       "attachment_dir": str(directory / "blobs")}
            app = ServerApplication(**storage)
            app.state.conversations["media-forward-group"] = ConversationRecord(
                "media-forward-group", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group")
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                saved = open_chat(alice, alice.actor)["conversation_id"]
                features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, "account_features_response")
                assert features["media_album_forward_supported"] is True
                assert features["media_album_forward_silent_supported"] is True
                app.drafts_service.save("u_alice", PEER, "Newer media forward draft")
                draft = deepcopy(app.drafts_service.get("u_alice", PEER))
                for shape in ("mixed", "videos"):
                    for count in (2, 10):
                        members = parts(shape, count)
                        original = send_source(alice, f"api.source.{shape}.{count}", members, saved)
                        for silent in (False, True):
                            for privacy in (0, 1, 2):
                                data = request(saved, original["message_ids"], PEER,
                                               f"api.forward.{shape}.{count}.{silent}.{privacy}",
                                               silent=silent, drop_author=privacy > 0,
                                               drop_media_captions=privacy == 2)
                                blobs = set(Path(storage["attachment_dir"]).glob("*.bin"))
                                with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saves:
                                    result = forward(alice, data)
                                    assert saves.call_count == 1
                                assert not result["replayed"] and len(result["messages"]) == count
                                assert result["message_ids"] == [row["message_id"] for row in result["messages"]]
                                assert len({row["grouped_id"] for row in result["messages"]}) == 1
                                assert result["messages"][0]["grouped_id"] != original["messages"][0]["grouped_id"]
                                for before, after, member in zip(original["messages"], result["messages"], members):
                                    bob.expect_delivery(after["message_id"])
                                    assert after["attachment_id"] == before["attachment_id"]
                                    assert photo_bytes(bob, after) == member["body"]
                                    assert after["mime_type"] == member["mime_type"]
                                    assert after["filename"] == member["filename"]
                                    assert after.get("document_media") == member.get("document_media")
                                    assert after["text"] == ("" if privacy == 2 else before["text"])
                                    assert after["formatting"] == (None if privacy == 2 else before["formatting"])
                                    assert after["silent"] is silent and not after["scheduled"]
                                    assert not after["scheduled_at_ms"] and not after["reply_to_message_id"]
                                    assert bool(after["forwarded_from_sender_user_id"]) is (privacy == 0)
                                assert set(Path(storage["attachment_dir"]).glob("*.bin")) == blobs
                                snapshot = deepcopy(app.state._runtime_payload())
                                with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saves:
                                    replay = forward(alice, data)
                                    assert saves.call_count == 0
                                assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                                assert replay["messages"] == result["messages"]
                                assert app.state._runtime_payload() == snapshot
                                assert app.drafts_service.get("u_alice", PEER) == draft
                                records.append(dict(backend=backend, case="canonical-reference",
                                                    shape=shape, count=count, silent=silent,
                                                    privacy=privacy, passed=True))
                                (evidence / "api-completed.json").write_text(
                                    json.dumps(records, indent=2) + "\n", encoding="utf-8")
                # Reuse one source for immutable-key, atomic failure and current replay boundaries.
                source = send_source(alice, "api.boundary.source", parts("mixed", 2), saved)
                data = request(saved, source["message_ids"], PEER, "api.boundary.forward", silent=True)
                before = deepcopy(app.state._runtime_payload())
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned media forward save fault")):
                    denied(alice, data, ErrorCode.UNKNOWN)
                assert app.state._runtime_payload() == before
                assert ServerApplication(**storage).state._runtime_payload() == before
                for changes, code in (
                    ({"source_message_ids": list(reversed(source["message_ids"]))}, ErrorCode.INVALID_INPUT_PAYLOAD),
                    ({"source_message_ids": source["message_ids"] * 2}, ErrorCode.INVALID_INPUT_PAYLOAD),
                    ({"source_message_ids": source["message_ids"][:1]}, ErrorCode.INVALID_INPUT_PAYLOAD),
                    ({"silent": 1}, ErrorCode.INVALID_INPUT_PAYLOAD),
                    ({"drop_media_captions": True}, ErrorCode.INVALID_INPUT_PAYLOAD),
                    ({"scheduled_at_ms": app.chat_service._now_ms() - 1}, ErrorCode.INVALID_INPUT_PAYLOAD),
                ):
                    snapshot = deepcopy(app.state._runtime_payload())
                    denied(alice, {**data, **changes}, code)
                    assert app.state._runtime_payload() == snapshot
                legacy = alice.request(MessageType.PHOTO_ALBUM_FORWARD_REQUEST, data)
                assert legacy["type"] == "error" and legacy["payload"]["code"] == ErrorCode.INVALID_ATTACHMENT_PAYLOAD.value
                # Rights change inside the existing commit boundary, after source validation.
                for right in (GroupPermission.PHOTO, GroupPermission.VIDEO):
                    policy = app.chat_service.group_policy("media-forward-group", "u_bob", None, None, None)[0]
                    commit = app.chat_service._commit_new_messages

                    def revoke(*args, **options):
                        app.chat_service.group_policy("media-forward-group", "u_bob",
                            policy.allowed & ~int(right), 0, policy.revision)
                        return commit(*args, **options)

                    restricted = {**data, "target_conversation_id": "media-forward-group",
                                  "request_id": "api.late." + right.name}
                    with patch.object(app.chat_service, "_commit_new_messages", revoke):
                        denied(alice, restricted, ErrorCode.GROUP_SEND_FORBIDDEN)
                    assert not app.state.conversations["media-forward-group"].messages
                    assert ("u_alice", restricted["request_id"]) not in app.state.message_send_receipts
                    current = app.chat_service.group_policy("media-forward-group", "u_bob", None, None, None)[0]
                    app.chat_service.group_policy("media-forward-group", "u_bob", policy.allowed, 0, current.revision)
                result = forward(alice, data)
                stored = next(row for row in app.state.conversations[PEER].messages
                              if row["message_id"] == result["message_ids"][0])
                original_key = stored["send_request_id"]
                stored["send_request_id"] = "owned-wrong-current-key"
                try:
                    denied(alice, data, ErrorCode.INVALID_INPUT_PAYLOAD)
                finally:
                    stored["send_request_id"] = original_key
                denied(alice, {**data, "silent": False}, ErrorCode.INVALID_INPUT_PAYLOAD)
                old_kind = alice.request(MessageType.PHOTO_ALBUM_FORWARD_REQUEST, data)
                assert old_kind["type"] == "error" and old_kind["payload"]["code"] == ErrorCode.INVALID_INPUT_PAYLOAD.value
                # Current destination visibility, not the original response snapshot, owns replay.
                for identifier in source["message_ids"]:
                    expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": saved, "message_ids": [identifier], "for_everyone": False,
                        "request_id": hashlib.sha256(identifier.encode()).hexdigest()[:32]}, "message_delete_batch_response")
                for index, identifier in enumerate(result["message_ids"]):
                    expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": PEER, "message_ids": [identifier], "for_everyone": True,
                        "request_id": hashlib.sha256(("target" + identifier).encode()).hexdigest()[:32]}, "message_delete_batch_response")
                    replay = forward(alice, data)
                    assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                    assert [row["message_id"] for row in replay["messages"]] == result["message_ids"][index + 1:]
                    tombstone = next(row for row in app.state.conversations[PEER].messages
                                     if row["message_id"] == identifier)
                    assert tombstone["deleted"] and "send_request_id" not in tombstone
                    tombstone["sender_user_id"] = "u_bob"
                    try:
                        denied(alice, data, ErrorCode.INVALID_INPUT_PAYLOAD)
                    finally:
                        tombstone["sender_user_id"] = "u_alice"
                # The common repair also covers the unchanged photo-only public route.
                photos = send_photos(alice, "api.legacy.tombstone.source", conversation_id=saved)
                photo_request = request(saved, photos["message_ids"], PEER, "api.legacy.tombstone.forward")
                no_video = deepcopy(app.state._runtime_payload())
                denied(alice, {**photo_request, "request_id": "api.photo-only.media-refused"},
                       ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                assert app.state._runtime_payload() == no_video
                photo_result = expect(alice, MessageType.PHOTO_ALBUM_FORWARD_REQUEST,
                                      photo_request, "photo_album_forward_response")
                for index, identifier in enumerate(photo_result["message_ids"]):
                    expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": PEER, "message_ids": [identifier], "for_everyone": True,
                        "request_id": hashlib.sha256(("legacy" + identifier).encode()).hexdigest()[:32]},
                        "message_delete_batch_response")
                    current = expect(alice, MessageType.PHOTO_ALBUM_FORWARD_REQUEST,
                                     photo_request, "photo_album_forward_response")
                    assert current["replayed"] and current["message_ids"] == photo_result["message_ids"]
                    assert [row["message_id"] for row in current["messages"]] == photo_result["message_ids"][index + 1:]
                records.append(dict(backend=backend, case="rollback-late-photo-video-rights-kind-current-replay", passed=True))
            with local_server(ServerApplication(**storage)) as address, Peer(address) as alice:
                alice.login("alice")
                replay = forward(alice, data)
                assert replay["replayed"] and replay["message_ids"] == result["message_ids"] and not replay["messages"]
            records.append(dict(backend=backend, case="durable-empty-replay-reconstruction", passed=True))
            (evidence / "api-completed.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")
            print("[ok] media forward API", backend, flush=True)
    return records


def sdk_checks(binary: Path, evidence: Path) -> list[dict]:
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=False)
    cases = [("media-normal", shape, count, silent, None) for shape in ("mixed", "videos")
             for count in (2, 10) for silent in (False, True)]
    cases += [(mode, "mixed", 2, True, None) for mode in (
        "media-drop-author", "media-drop-captions", "media-lost", "media-current-partial",
        "media-current-empty", "media-current-edited", "media-revoked", "media-schedule-refused")]
    cases += [("media-old-capability", "mixed", 2, quiet, (name, value))
              for name, quiet in (("media_album_forward_supported", False),
                                  ("media_album_forward_silent_supported", True))
              for value in (None, False, "true")]
    cases.append(("media-normal", "mixed", 2, True, ("photo_album_forward_supported", False)))
    cases += [("media-bad-" + name, "mixed", 2, True, None) for name in (
        "order", "document", "no-video", "quiet", "source", "actor", "group", "date", "type")]
    records = []
    for backend in ("json", "sqlite"):
        for number, (mode, shape, count, silent, override) in enumerate(cases):
            folder = evidence / f"{backend}-{number}-{mode}-{shape}-{count}-{silent}"
            folder.mkdir()
            with owned_directory(folder, "sdk") as directory:
                storage = {"state_file" if backend == "json" else "db_file": str(directory / "state"),
                           "attachment_dir": str(directory / "blobs")}
                app = ServerApplication(**storage)
                calls = []
                mutated = []
                dropped = []
                original_dispatch = app.dispatch

                def dispatch(message, **options):
                    if message.get("type") == FORWARD.value:
                        calls.append(deepcopy(message["payload"]))
                    response = original_dispatch(message, **options)
                    if response.get("type") == "account_features_response" and override:
                        name, value = override
                        if value is None:
                            response["payload"].pop(name, None)
                        else:
                            response["payload"][name] = value
                    if response.get("type") == "account_features_response" and mode == "media-schedule-refused":
                        response["payload"].pop("media_album_forward_schedule_supported", None)
                    if response.get("type") == RESPONSE and mode.startswith("media-bad-") and not mutated:
                        response = deepcopy(response)
                        body = response["payload"]
                        fault = mode.removeprefix("media-bad-")
                        if fault == "order":
                            body["message_ids"].reverse()
                        elif fault == "document":
                            body["messages"][-1]["document_media"]["kind"] = "animation"
                        elif fault == "no-video":
                            for row in body["messages"]:
                                row.update(mime_type="image/png", document_media=None)
                        elif fault == "quiet":
                            body["silent"] = not body["silent"]
                        elif fault == "source":
                            body["source_message_ids"].reverse()
                        elif fault == "actor":
                            body["messages"][-1]["sender_user_id"] = "u_bob"
                        elif fault == "group":
                            body["messages"][-1]["grouped_id"] = "media_group_" + "f" * 32
                        elif fault == "date":
                            body["messages"][-1].update(scheduled=True, scheduled_at_ms=1900000000000)
                        elif fault == "type":
                            body["replayed"] = 1
                        else:
                            raise AssertionError(fault)
                        mutated.append(fault)
                    return response

                app.dispatch = dispatch

                def configure(server):
                    if mode == "media-lost":
                        dropped.extend([drop_first_reply(server,
                            lambda frame: frame.get("type") == RESPONSE
                            and not frame.get("correlation_id", "").startswith("push_"), "request_id")])

                with local_server(app, configure) as address, Peer(address) as alice:
                    alice.login("alice")
                    saved = open_chat(alice, alice.actor)["conversation_id"]
                    members = parts(shape, count)
                    source = send_source(alice, "sdk.media.source", members, saved)
                    key = "sdk.media.forward"
                    data = request(saved, source["message_ids"], PEER, key, silent=silent)
                    manifest = dict(source=saved, target=PEER, ids=source["message_ids"],
                                    request_id=key, silent=silent, videos_only=shape == "videos",
                                    visible_count=count)
                    if mode.startswith("media-current-"):
                        current = forward(alice, data)
                        manifest["canonical_ids"] = current["message_ids"]
                        if mode == "media-current-edited":
                            expect(alice, MessageType.MESSAGE_EDIT, {
                                "conversation_id": PEER, "message_id": current["message_ids"][0],
                                "text": "Current forwarded edit"}, "message_edited")
                        else:
                            removed = (current["message_ids"] if mode == "media-current-empty"
                                       else current["message_ids"][1:])
                            for identifier in removed:
                                expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                                    "conversation_id": PEER, "message_ids": [identifier], "for_everyone": True,
                                    "request_id": hashlib.sha256(identifier.encode()).hexdigest()[:32]},
                                    "message_delete_batch_response")
                            manifest["visible_count"] -= len(removed)
                        # The original source is no longer available; receipt authority remains.
                        expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                            "conversation_id": saved, "message_ids": source["message_ids"], "for_everyone": True,
                            "request_id": "4" * 32}, "message_delete_batch_response")
                    if mode == "media-revoked":
                        app.block_mute_service.block("u_bob", "u_alice")
                        manifest["expected_error"] = ErrorCode.BLOCKED_BY_RECIPIENT.value
                    (folder / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
                    (folder / "photo.png").write_bytes(PHOTOS[0][1])
                    (folder / "video.mp4").write_bytes(parts("videos", 2)[0]["body"])
                    calls.clear()
                    command = [str(binary), str(address[1]), mode, str(folder / "manifest.json"),
                               str(folder / "photo.png"), str(folder / "video.mp4")]
                    with (folder / "sdk.log").open("w", encoding="utf-8") as log:
                        result = subprocess.run(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, timeout=90)
                    assert result.returncode == 0, folder / "sdk.log"
                    refusal = mode in {"media-old-capability", "media-schedule-refused", "media-revoked"}
                    assert len(calls) == (0 if mode in {"media-old-capability", "media-schedule-refused"}
                                          else 1 if mode == "media-revoked"
                                          else 3 if mode.startswith("media-bad-") or mode == "media-lost" else 2)
                    assert bool(mutated) is mode.startswith("media-bad-")
                    assert bool(dropped and dropped[0]) is (mode == "media-lost")
                    assert refusal is (("u_alice", key) not in app.state.message_send_receipts)
                    receipt = app.state.message_send_receipts.get(("u_alice", key))
                    if receipt:
                        rows = [row for row in app.state.conversations[PEER].messages
                                if row["message_id"] in receipt.message_ids]
                        assert len(rows) == count and len(receipt.message_ids) == count
                record = dict(backend=backend, mode=mode, shape=shape, count=count, silent=silent,
                              override=override, passed=True, forward_calls=len(calls),
                              mutated=mutated, dropped=dropped[0] if dropped else [])
                records.append(record)
                (folder / "proof.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
                (evidence / "completed.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")
            print("[ok] media forward SDK", backend, number, mode, flush=True)
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
    (evidence / "proof.json").write_text(json.dumps(dict(passed=True, binary_sha256=digest, cases=records,
        boundary="Compiled Qt-free typed SDK/real TCP JSON-SQLite and original synthetic media;raw capability/receipt and committed ACK faults are explicit. Separate SDK invocations are real client processes;native driver separately proves distinct service PIDs."), indent=2) + "\n", encoding="utf-8")
    return records


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    if args.sdk_only and not args.sdk_binary:
        parser.error("--sdk-only requires --sdk-binary")
    records = [] if args.sdk_only else api_checks(args.evidence_dir)
    sdk = sdk_checks(args.sdk_binary, args.evidence_dir / "sdk") if args.sdk_binary else None
    result = dict(passed=True, cases=records, sdk=sdk,
                  boundary="Real owned TCP JSON/SQLite;generated PNG/hash-bound MP4 and explicit save/late-rights fixtures. SDK claims require its supplied binary/proof;object reconstruction is not a distinct service PID. Native/process/visual and full-stage acceptance remain separate.")
    (args.evidence_dir / "proof.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
