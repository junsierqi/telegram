"""Verify original photo-group scheduling against owned real durable services.

Generated PNGs and explicit instance clocks are fixtures. Production permission,
original receipts, persistence and maintenance supply the observed results.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_desktop_photo_album_forward import PHOTOS, open_chat, send_album
from server.server.app import ServerApplication
from server.server.protocol import MessageType

TARGET = "conv_alice_bob"


def expect(peer: Peer, kind: MessageType, payload: dict, response_type: str) -> dict:
    response = peer.request(kind, payload)
    assert response["type"] == response_type, response
    return response["payload"]


def history(peer: Peer, target: str = TARGET) -> list[dict]:
    response = expect(peer, MessageType.CONVERSATION_SYNC, {
        "conversation_ids": [target], "history_limits": {target: 100},
    }, "conversation_sync")
    return response["conversations"][0]["messages"]


def queue(peer: Peer, target: str = TARGET) -> list[dict]:
    return expect(peer, MessageType.SCHEDULED_MESSAGES_LIST_REQUEST,
        {"conversation_id": target}, "scheduled_messages_response")["messages"]


def other_login(peer: Peer) -> None:
    payload = expect(peer, MessageType.LOGIN_REQUEST, {
        "username": "alice", "password": "alice_pw", "device_id": "scheduled-group-other-device",
    }, "login_response")
    peer.credential = payload["session_id"]
    peer.actor = payload["user_id"]


def photo_bytes(peer: Peer, row: dict) -> bytes:
    response = expect(peer, MessageType.ATTACHMENT_FETCH_REQUEST,
        {"attachment_id": row["attachment_id"]}, "attachment_fetch_response")
    return base64.b64decode(response["content_b64"], validate=True)


def seed_album(peer: Peer, key: str, count: int, source: str, media_shape: str | None) -> dict:
    if not media_shape:
        return send_album(peer, key, [PHOTOS[index % 2] for index in range(count)], conversation_id=source)
    from scripts.validate_media_album_forwards import parts, send_source

    members = parts(media_shape, count)
    for index, member in enumerate(members):
        member["text"] = "Second" if index % 2 else "First"
    return send_source(peer, key, members, source)


def original_bytes(index: int, media_shape: str | None) -> bytes:
    if media_shape and (media_shape == "videos" or index % 2):
        from scripts.validate_business_bot_video import video_fixture

        return video_fixture()[0]
    return PHOTOS[index % 2][1]


def api_checks(records: list[dict], media_shape: str | None = None) -> None:
    forward_kind = MessageType.MEDIA_ALBUM_FORWARD_REQUEST if media_shape else MessageType.PHOTO_ALBUM_FORWARD_REQUEST
    forward_response = "media_album_forward_response" if media_shape else "photo_album_forward_response"
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-photo-group-") as temporary:
            folder = Path(temporary)
            storage = {"state_file" if backend == "json" else "db_file": str(folder / "state")}
            offset = [0.0]
            clock = lambda: time.time() + offset[0]
            app = ServerApplication(clock=clock, **storage)
            app.chat_service._now_ms = lambda: int(clock() * 1000)
            groups = []
            deleted = set()
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as other:
                alice.login("alice")
                bob.login("bob")
                other_login(other)
                features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, "account_features_response")
                assert features["message_forward_schedule_supported"] is True
                assert features["photo_album_forward_schedule_supported"] is True
                if media_shape:
                    assert features["media_album_forward_schedule_supported"] is True
                source = open_chat(alice, alice.actor)["conversation_id"]
                original = seed_album(alice, "scheduled-group-source", 10, source, media_shape)
                originals = original["messages"]
                app.drafts_service.save("u_alice", source, "Keep original source cloud draft")
                source_draft = deepcopy(app.drafts_service.get("u_alice", source))
                baseline = {row["message_id"] for row in history(bob)}
                due = int(clock() * 1000) + 120000
                if media_shape:
                    rejected = {
                        "source_conversation_id": source,
                        "source_message_ids": original["message_ids"][:2],
                        "target_conversation_id": TARGET,
                        "request_id": "scheduled.group.save.failure",
                        "scheduled_at_ms": due,
                    }
                    before = deepcopy(app.state._runtime_payload())
                    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned schedule save fault")):
                        failure = expect(alice, forward_kind, rejected, "error")
                    assert failure["code"] == "unknown", failure
                    assert app.state._runtime_payload() == before
                    assert ServerApplication(clock=clock, **storage).state._runtime_payload() == before
                    records.append({"backend": backend, "case": "scheduled-save-rollback",
                                    "no_partial_effects": True})
                for count in (2, 10):
                    for silent in (False, True):
                        for flags in (0, 1, 2):
                            label = f"{count}-{int(silent)}-{flags}"
                            request = {"source_conversation_id": source,
                                "source_message_ids": original["message_ids"][:count],
                                "target_conversation_id": TARGET, "request_id": "scheduled.group.api." + label,
                                "drop_author": flags > 0, "drop_media_captions": flags == 2,
                                "silent": silent, "scheduled_at_ms": due}
                            result = expect(alice, forward_kind,
                                request, forward_response)
                            assert not result["replayed"] and len(result["message_ids"]) == count
                            assert len(result["messages"]) == count and result["silent"] is silent
                            for index, member in enumerate(result["messages"]):
                                assert member["scheduled"] and member["scheduled_at_ms"] == due
                                assert member["created_at_ms"] == due and member["silent"] is silent
                                assert member["attachment_id"] == originals[index]["attachment_id"]
                                assert member["mime_type"] == originals[index]["mime_type"]
                                assert member.get("document_media") == originals[index].get("document_media")
                                assert member.get("formatting") == (None if flags == 2 else originals[index].get("formatting"))
                                assert member["text"] == ("" if flags == 2 else originals[index]["text"])
                                assert bool(member["forwarded_from_message_id"]) == (flags == 0)
                                assert member["grouped_id"] == result["messages"][0]["grouped_id"]
                                assert member["grouped_id"] != originals[index]["grouped_id"]
                            replay = expect(alice, forward_kind,
                                request, forward_response)
                            assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                            groups.append((request, result))
                            assert {row["message_id"] for row in history(bob)} == baseline
                            records.append({"backend": backend, "case": "fresh-" + label,
                                "sender_only_before_due": True, "original_group_replay": True})
                queued_ids = {identifier for _, result in groups for identifier in result["message_ids"]}
                assert {row["message_id"] for row in queue(alice)} == queued_ids
                ordinary = {**groups[0][0], "request_id": "scheduled.group.legacy"}
                del ordinary["scheduled_at_ms"]
                legacy = expect(alice, forward_kind,
                    ordinary, forward_response)
                assert all(not row["scheduled"] and not row["scheduled_at_ms"] for row in legacy["messages"])
                zero = expect(alice, forward_kind,
                    {**ordinary, "scheduled_at_ms": 0}, forward_response)
                assert zero["replayed"] and zero["message_ids"] == legacy["message_ids"]
                baseline.update(legacy["message_ids"])
                records.append({"backend": backend, "case": "default-zero-compatible", "same_receipt": True})
                for index, value in enumerate((True, 1.5, -1, 253402300800000, int(clock() * 1000) - 1)):
                    expect(alice, forward_kind,
                        {**groups[0][0], "request_id": "scheduled.group.invalid." + str(index),
                            "scheduled_at_ms": value}, "error")
                expect(alice, forward_kind,
                    {**groups[0][0], "scheduled_at_ms": due + 1}, "error")
                expect(bob, forward_kind,
                    {**groups[0][0], "request_id": "scheduled.group.foreign.source"}, "error")
                assert {row["message_id"] for row in queue(alice)} == queued_ids
                assert {row["message_id"] for row in history(bob)} == baseline
                records.append({"backend": backend, "case": "invalid-date-authority-conflict",
                    "no_partial_effects": True})
                first = groups[0][1]["message_ids"][0]
                expect(other, MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
                    {"conversation_id": TARGET, "message_id": first, "scheduled_at_ms": due + 60000},
                    "message_deliver")
                current = expect(alice, forward_kind,
                    groups[0][0], forward_response)
                assert current["message_ids"] == groups[0][1]["message_ids"]
                assert current["messages"][0]["scheduled_at_ms"] == due + 60000
                assert current["messages"][1]["scheduled_at_ms"] == due
                released = groups[1][1]["message_ids"][-1]
                expect(other, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                    {"conversation_id": TARGET, "message_id": released}, "message_deliver")
                current = expect(alice, forward_kind,
                    groups[1][0], forward_response)
                assert not current["messages"][-1]["scheduled"] and not current["messages"][-1]["scheduled_at_ms"]
                for group_index, all_members in ((2, False), (3, True)):
                    identifiers = groups[group_index][1]["message_ids"]
                    for identifier in identifiers if all_members else identifiers[:1]:
                        expect(other, MessageType.MESSAGE_DELETE,
                            {"conversation_id": TARGET, "message_id": identifier}, "message_deleted")
                        deleted.add(identifier)
                    current = expect(alice, forward_kind,
                        groups[group_index][0], forward_response)
                    assert current["message_ids"] == identifiers
                    assert len(current["messages"]) == (0 if all_members else len(identifiers) - 1)
                assert app.drafts_service.get("u_alice", source) == source_draft
                if media_shape:
                    expect(alice, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": source, "message_ids": original["message_ids"],
                        "for_everyone": True, "request_id": "6" * 32,
                    }, "message_delete_batch_response")
                    current = expect(alice, forward_kind, groups[0][0], forward_response)
                    assert current["replayed"] and current["message_ids"] == groups[0][1]["message_ids"]
                records.append({"backend": backend, "case": "per-member-current-authority",
                    "reschedule_one": True, "send_one_now": True, "partial_and_empty_delete": True})
            del app
            restored = ServerApplication(clock=clock, **storage)
            restored.chat_service._now_ms = lambda: int(clock() * 1000)
            with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                expected = queued_ids - deleted
                assert {row["message_id"] for row in queue(alice)} == expected - {released}
                assert {row["message_id"] for row in history(bob)} == baseline | {released}
                offset[0] = 130
                restored.maintain()
                assert {row["message_id"] for row in queue(alice)} == {first}
                assert {row["message_id"] for row in history(bob)} == baseline | (expected - {first})
                mixed = expect(alice, forward_kind,
                    groups[0][0], forward_response)
                assert mixed["replayed"] and mixed["messages"][0]["scheduled"]
                assert not mixed["messages"][1]["scheduled"]
                offset[0] = 200
                restored.maintain()
                assert not queue(alice)
                delivered = {row["message_id"]: row for row in history(bob)}
                assert set(delivered) == baseline | expected
                for request, original_result in groups:
                    replay = expect(alice, forward_kind,
                        request, forward_response)
                    assert replay["replayed"] and replay["message_ids"] == original_result["message_ids"]
                    assert all(not row["scheduled"] and not row["scheduled_at_ms"] for row in replay["messages"])
                    for member in replay["messages"]:
                        index = original_result["message_ids"].index(member["message_id"])
                        assert photo_bytes(bob, member) == original_bytes(index, media_shape)
                restored.maintain()
                assert len(history(bob)) == len(baseline | expected)
                assert restored.drafts_service.get("u_alice", source) == source_draft
                records.append({"backend": backend, "case": "restart-current-due-release",
                    "clock_offsets_seconds": [130, 200], "late_original_replay": True,
                    "exact_once_members": len(expected), "source_cloud_draft_preserved": True})
    app = ServerApplication()
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        source = open_chat(alice, alice.actor)["conversation_id"]
        original = seed_album(alice, "scheduled-group-real-clock", 2, source, media_shape)
        before = {row["message_id"] for row in history(bob)}
        request = {"source_conversation_id": source, "source_message_ids": original["message_ids"],
            "target_conversation_id": TARGET, "request_id": "scheduled.group.wall.clock",
            "scheduled_at_ms": int(time.time() * 1000) + 1500}
        result = expect(alice, forward_kind, request, forward_response)
        assert {row["message_id"] for row in history(bob)} == before
        deadline = time.monotonic() + 5
        while queue(alice) and time.monotonic() < deadline:
            time.sleep(0.05)
        assert not queue(alice)
        copies = [row for row in history(bob) if row["message_id"] not in before]
        assert [row["message_id"] for row in copies] == result["message_ids"]
        records.append({"case": "real-wall-clock-group-release", "members": len(copies),
            "no_clock_override": True})


def sdk_checks(binary: Path, folder: Path, records: list[dict], media_shape: str | None = None) -> None:
    forward_kind = MessageType.MEDIA_ALBUM_FORWARD_REQUEST if media_shape else MessageType.PHOTO_ALBUM_FORWARD_REQUEST
    forward_response = "media_album_forward_response" if media_shape else "photo_album_forward_response"
    capability = "media_album_forward_schedule_supported" if media_shape else "photo_album_forward_schedule_supported"
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    scenarios = [("scheduled-normal", "", count, flags, silent)
        for count in (2, 10) for flags in (0, 1, 2) for silent in (False, True)]
    scenarios += [(mode, "", 2, 0, True) for mode in (
        "scheduled-lost", "scheduled-lost-due", "scheduled-current-rescheduled",
        "scheduled-current-mixed", "scheduled-current-deleted", "scheduled-current-empty",
        "scheduled-current-due", "scheduled-old-capability", "scheduled-conflict",
        "scheduled-revoked")]
    if media_shape:
        scenarios += [("scheduled-old-capability", variant, 2, 0, True)
                      for variant in ("missing", "nonboolean")]
    scenarios += [("scheduled-malformed", variant, 2, 0, False) for variant in (
        "state-type", "fractional-date", "fractional-created", "negative-date",
        "incoherent-state", "repeat-type", "different-fresh-date")]
    for backend in ("json", "sqlite"):
        for mode, variant, count, flags, silent in scenarios:
            label = f"{mode}-{variant or 'base'}-{count}-{flags}-{int(silent)}"
            evidence = folder / "sdk" / backend / label
            evidence.mkdir(parents=True)
            with tempfile.TemporaryDirectory(prefix="owned-group-sdk-") as temporary:
                root = Path(temporary)
                storage = {"state_file" if backend == "json" else "db_file": str(root / "state")}
                offset = [0.0]
                clock = lambda: time.time() + offset[0]
                app = ServerApplication(clock=clock, **storage)
                app.chat_service._now_ms = lambda: int(clock() * 1000)
                original_dispatch = app.dispatch
                observed = {"requests": [], "responses": [], "corruptions": [], "feature_refusals": 0}

                def dispatch(message, **options):
                    response = original_dispatch(message, **options)
                    if (message.get("type") == MessageType.ACCOUNT_FEATURES_GET_REQUEST
                            and mode == "scheduled-old-capability"):
                        response = deepcopy(response)
                        if variant == "missing":
                            response["payload"].pop(capability, None)
                        else:
                            response["payload"][capability] = "true" if variant == "nonboolean" else False
                        assert response["payload"]["message_forward_schedule_supported"]
                        observed["feature_refusals"] += 1
                    if message.get("type") != forward_kind:
                        return response
                    observed["requests"].append(deepcopy(message["payload"]))
                    observed["responses"].append(deepcopy(response))
                    if response["type"] != forward_response or response["payload"]["replayed"]:
                        return response
                    if mode == "scheduled-lost-due":
                        offset[0] = 90.0
                    if mode != "scheduled-malformed" or observed["corruptions"]:
                        return response
                    response = deepcopy(response)
                    member = response["payload"]["messages"][0]
                    if variant == "state-type":
                        member["scheduled"] = "true"
                    elif variant == "fractional-date":
                        member["scheduled_at_ms"] += 0.5
                    elif variant == "fractional-created":
                        member["created_at_ms"] += 0.5
                    elif variant == "negative-date":
                        member["scheduled_at_ms"] = -1
                    elif variant == "incoherent-state":
                        member["scheduled"] = False
                    elif variant == "repeat-type":
                        member["schedule_repeat_period"] = "0"
                    else:
                        member["scheduled_at_ms"] += 1
                        member["created_at_ms"] += 1
                    observed["corruptions"].append(variant)
                    return response

                app.dispatch = dispatch
                dropped = []

                def configure(server):
                    nonlocal dropped
                    if "lost" in mode:
                        dropped = drop_first_reply(server, lambda response:
                            response.get("type") == forward_response
                            and not response["payload"]["replayed"], "request_id")

                with local_server(app, configure=configure) as address, Peer(address) as alice, Peer(address) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    source = open_chat(alice, alice.actor)["conversation_id"]
                    original = seed_album(alice, "scheduled-sdk-source", count, source, media_shape)
                    target = TARGET
                    if mode == "scheduled-revoked":
                        target = expect(bob, MessageType.CONVERSATION_CREATE, {"peer_kind": "group",
                            "title": "Owned group scheduling authority",
                            "participant_user_ids": ["u_alice", "u_bob"]},
                            "conversation_updated")["conversation_id"]
                    before = {row["message_id"] for row in history(bob, target)}
                    due = int(clock() * 1000) + 60000
                    request = {"source_conversation_id": source, "source_message_ids": original["message_ids"],
                        "target_conversation_id": target, "request_id": "sdk.photo.album.forward",
                        "scheduled_at_ms": due, "silent": silent,
                        "drop_author": flags > 0, "drop_media_captions": flags == 2}
                    canonical = None
                    deleted = set()
                    released = set()
                    if mode.startswith("scheduled-current-") or mode in ("scheduled-conflict", "scheduled-revoked"):
                        canonical = expect(alice, forward_kind,
                            request, forward_response)
                        with Peer(address) as other:
                            other_login(other)
                            ids = canonical["message_ids"]
                            if mode in ("scheduled-current-rescheduled", "scheduled-current-mixed"):
                                expect(other, MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
                                    {"conversation_id": target, "message_id": ids[0],
                                        "scheduled_at_ms": due + 60000}, "message_deliver")
                            if mode == "scheduled-current-mixed":
                                expect(other, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                                    {"conversation_id": target, "message_id": ids[-1]}, "message_deliver")
                                released.add(ids[-1])
                            if mode in ("scheduled-current-deleted", "scheduled-current-empty"):
                                for identifier in ids if mode.endswith("empty") else ids[:1]:
                                    expect(other, MessageType.MESSAGE_DELETE,
                                        {"conversation_id": target, "message_id": identifier}, "message_deleted")
                                    deleted.add(identifier)
                        if mode == "scheduled-current-due":
                            offset[0] = 90.0
                            app.maintain()
                            released.update(ids)
                        if mode == "scheduled-revoked":
                            expect(alice, MessageType.CONVERSATION_LEAVE_REQUEST,
                                {"conversation_id": target, "confirmed": True}, "conversation_updated")
                        if mode == "scheduled-conflict":
                            request["scheduled_at_ms"] += 1
                    observed["requests"].clear()
                    observed["responses"].clear()
                    manifest = {"source": source, "ids": original["message_ids"], "target": target,
                        "scheduled_at_ms": request["scheduled_at_ms"], "silent": silent,
                        "drop_author": flags > 0, "drop_media_captions": flags == 2,
                        "media_album": bool(media_shape), "videos_only": media_shape == "videos"}
                    if canonical:
                        manifest["canonical_ids"] = canonical["message_ids"]
                    manifest_path = evidence / "manifest.json"
                    manifest_path.write_bytes(json.dumps(manifest).encode("utf-8"))
                    paths = []
                    for index in range(2):
                        path = evidence / f"original-{index}.png"
                        path.write_bytes(original_bytes(index, media_shape))
                        paths.append(str(path.resolve()))
                    command = [str(binary), str(address[1]), mode, str(manifest_path.resolve()), *paths]
                    with (evidence / "sdk.log").open("w", encoding="utf-8") as stream:
                        result = subprocess.run(command, cwd=ROOT, stdout=stream,
                            stderr=subprocess.STDOUT, timeout=45)
                    observed["dropped_request_ids"] = list(dropped)
                    (evidence / "observed.json").write_bytes(json.dumps(observed, indent=2).encode("utf-8"))
                    assert result.returncode == 0, (label, (evidence / "sdk.log").read_text())
                    requests = observed["requests"]
                    refused = mode in ("scheduled-old-capability", "scheduled-conflict", "scheduled-revoked")
                    if mode == "scheduled-old-capability":
                        assert not requests and observed["feature_refusals"]
                    else:
                        assert requests and all({"silent": False, **row} == request for row in requests)
                        assert all(row == requests[0] for row in requests)
                    if "lost" in mode:
                        assert dropped == [request["request_id"]] and len(requests) == 3
                    if mode == "scheduled-malformed":
                        assert observed["corruptions"] == [variant] and len(requests) == 3
                    responses = [row["payload"] for row in observed["responses"]
                        if row["type"] == forward_response]
                    if not canonical and responses:
                        canonical = responses[0]
                    ids = set(canonical["message_ids"]) if canonical else set()
                    if mode == "scheduled-lost-due":
                        released = ids
                    visible = {row["message_id"] for row in history(bob, target)} - before
                    assert visible == released
                    if mode != "scheduled-revoked":
                        assert {row["message_id"] for row in queue(alice, target)} == ids - deleted - released
                    assert not refused or not responses
                restored = ServerApplication(clock=clock, **storage)
                restored.chat_service._now_ms = lambda: int(clock() * 1000)
                with local_server(restored) as address, Peer(address) as bob:
                    bob.login("bob")
                    offset[0] = 200.0
                    restored.maintain()
                    copies = [row for row in history(bob, target) if row["message_id"] not in before]
                    expected = set() if mode == "scheduled-revoked" else ids - deleted
                    assert {row["message_id"] for row in copies} == expected and len(copies) == len(expected)
                assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
                records.append({"backend": backend, "case": label, "exit": 0,
                    "binary_sha256": digest, "original_rpc_timeout_ms": 3000,
                    "forward_dispatches": len(requests), "restart_and_actual_maintain": True})


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--media-shape", choices=("mixed", "videos"))
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    records = []
    failure = None
    passed = False
    try:
        api_checks(records, args.media_shape)
        if args.sdk_binary:
            sdk_checks(args.sdk_binary, args.evidence_dir, records, args.media_shape)
        passed = True
    except Exception as error:
        failure = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        (args.evidence_dir / "proof.json").write_bytes(json.dumps({"passed": passed,
            "error": failure, "cases": records, "sdk_binary_supplied": bool(args.sdk_binary),
            "validation_type": "real-product-path owned TCP JSON/SQLite original group scheduling",
            "fixtures": "Generated PNGs, declared instance clock offsets plus separate real-wall-clock control",
            "whole_stages_accepted": False}, indent=2).encode("utf-8"))
    print("[ok] scheduled original photo-group API", len(records), flush=True)


if __name__ == "__main__":
    main()
