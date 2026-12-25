"""Check real atomic Story management, durable retry and optional Qt-free SDK.

Save failures, dropped/malformed replies and receipt clock/capacity are named
owned fixtures. CLI restarts use the actual public Python service process.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import nullcontext
from copy import deepcopy
import json
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.story_management_receipts import (
    FEATURE_KEY, MAX_RECEIPTS_PER_ACCOUNT, RECEIPT_TTL_MS,
)


def request(peer: Peer, kind: T, payload: dict, expected: str) -> dict:
    response = peer.request(kind, payload)
    assert response.get("type") == expected, response.get("payload", {}).get("code")
    return response["payload"]


def publish(peer: Peer, *, audience: str = "public") -> str:
    return request(peer, T.STORY_PUBLISH_REQUEST, {
        "caption": "Owned Story management fixture", "audience": audience,
        "content_b64": base64.b64encode(png()).decode("ascii"), "on_profile": True,
    }, "story_updated")["story_id"]


def batch(ids: list[str], operation: str, request_id: str | None = None) -> dict:
    return {"story_ids": list(ids), "operation": operation,
            "request_id": request_id or secrets.token_hex(16)}


def acknowledge(peer: Peer, payload: dict) -> dict:
    result = request(peer, T.STORY_MANAGE_BATCH_REQUEST, payload, "story_manage_batch_response")
    assert result == {"owner_user_id": peer.actor, "operation": payload["operation"],
                      "managed_story_ids": payload["story_ids"], "request_id": payload["request_id"]}
    return result


def domain_state(app: ServerApplication) -> tuple:
    return deepcopy((app.state.stories, app.state.account_features,
                     app.state.story_source_orders, app.state.story_read_boundaries))


def reject(app: ServerApplication, peer: Peer, payload: dict, code: str) -> None:
    before = domain_state(app)
    result = request(peer, T.STORY_MANAGE_BATCH_REQUEST, payload, "error")
    assert result["code"] == code, result["code"]
    assert domain_state(app) == before, "Rejected selection changed Story/album/receipt/read state"


def verify_component(storage: dict, media: Path) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        own = [publish(alice), publish(alice, audience="only_me"), publish(alice)]
        descriptor = request(alice, T.STORY_DETAILS_REQUEST, {"story_id": own[0]}, "story_updated")
        assert descriptor["pinned_to_top"] is False, "An unpinned Story acquired a pin decoration"
        foreign = publish(bob)
        request(bob, T.STORY_READ_REQUEST, {"story_id": own[0], "record_view": False}, "story_updated")
        boundary = deepcopy(app.state.story_read_boundaries)
        order = deepcopy(app.state.story_source_orders)
        album = request(alice, T.STORY_ALBUM_MUTATE_REQUEST, {
            "operation": "create", "revision": 0, "title": "Owned references", "story_ids": own,
        }, "story_albums_response")
        assert album["revision"] == 1
        valid = batch(own[:2], "delete")
        with Peer(endpoint) as unauthenticated:
            reject(app, unauthenticated, valid, "invalid_session")
        before = domain_state(app)
        spoofed = alice.request(T.STORY_MANAGE_BATCH_REQUEST, valid, actor=bob.actor)
        assert spoofed["type"] == "error" and spoofed["payload"]["code"] == "session_actor_mismatch"
        assert domain_state(app) == before
        for payload in (
            {**valid, "story_ids": []}, {**valid, "story_ids": own[0]},
            {**valid, "story_ids": [own[0], own[0]]}, {**valid, "story_ids": [True]},
            {**valid, "story_ids": [own[0]] * 101}, {**valid, "operation": "pin"},
            {**valid, "operation": True}, {**valid, "request_id": True},
            {**valid, "request_id": "F" * 32}, {**valid, "request_id": "f" * 33},
        ):
            reject(app, alice, payload, "invalid_input_payload")
        reject(app, alice, batch([own[0], foreign], "delete"), "unknown_message")
        reject(app, alice, batch([own[0], "story_" + "0" * 32], "delete"), "unknown_message")
        reject(app, bob, valid, "unknown_message")

        remove = batch(own[:2], "remove_from_profile")
        acknowledge(alice, remove)
        assert all(not app.state.stories[value].on_profile for value in own[:2])
        assert app.state.stories[own[2]].on_profile
        acknowledge(alice, remove)
        acknowledge(alice, batch(own[:2], "add_to_profile"))
        assert all(app.state.stories[value].on_profile for value in own)
        assert app.state.story_read_boundaries == boundary and app.state.story_source_orders == order

        before = domain_state(app)
        original_save = app.state.save_runtime_state
        staged_failures = []

        def fail_staged_save() -> None:
            if all(value not in app.state.stories for value in own[:2]):
                staged = app.state.account_features[alice.actor]
                assert valid["request_id"] in staged[FEATURE_KEY]
                assert staged["story_albums"]["revision"] == 2
                assert staged["story_albums"]["albums"][album["albums"][0]["album_id"]]["story_ids"] == [own[2]]
                staged_failures.append(True)
                raise OSError("Owned staged Story save failure")
            original_save()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_staged_save):
            reject(app, alice, valid, "unknown")
        assert staged_failures == [True] and domain_state(app) == before
        for identifier in own:
            result = request(alice, T.STORY_PHOTO_REQUEST,
                             {"story_id": identifier, "mark_viewed": False}, "story_photo_response")
            assert base64.b64decode(result["content_b64"], validate=True) == png()
        acknowledge(alice, valid)
        committed = domain_state(app)
        acknowledge(alice, {**valid, "story_ids": list(reversed(valid["story_ids"]))})
        assert domain_state(app) == committed
        reject(app, alice, {**valid, "operation": "remove_from_profile"}, "invalid_input_payload")
        reject(app, alice, {**valid, "story_ids": [own[2]]}, "invalid_input_payload")
        assert set(app.state.stories) == {own[2], foreign}
        assert app.state.story_read_boundaries == boundary and app.state.story_source_orders == order
        current = request(alice, T.STORY_ALBUMS_REQUEST, {}, "story_albums_response")
        assert current["revision"] == 2
        assert [row["story_id"] for row in current["albums"][0]["stories"]] == [own[2]]
        # The old public single operation and its response remain compatible.
        old = request(alice, T.STORY_MANAGE_REQUEST,
                      {"story_id": own[2], "operation": "remove_from_profile"}, "story_updated")
        assert old["story_id"] == own[2] and not old["on_profile"] and not old["removed"]
        request(alice, T.STORY_MANAGE_REQUEST,
                {"story_id": own[2], "operation": "add_to_profile"}, "story_updated")
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        before = domain_state(restored)
        acknowledge(alice, valid)
        assert domain_state(restored) == before
        assert set(restored.state.stories) == {own[2], foreign}
        assert restored.state.story_read_boundaries == boundary
    return {"passed": True, "selected": 2, "rollback_after_staging": True,
            "durable_receipt_replay": True, "remaining_own": 1, "foreign_retained": True}


def verify_cli_restart(root: Path, evidence: Path, storage: str) -> dict:
    root.mkdir()
    with cli_server(root, evidence, storage + "-before", storage, None) as (first, endpoint):
        first_pid = first.pid
        with Peer(endpoint) as alice:
            alice.login("alice")
            own = [publish(alice) for _ in range(3)]
            payload = batch(own[:2], "delete")
            acknowledge(alice, payload)
    assert first.poll() is not None
    with cli_server(root, evidence, storage + "-after", storage, None) as (second, endpoint):
        assert second.pid != first_pid
        with Peer(endpoint) as alice:
            alice.login("alice")
            acknowledge(alice, payload)
            listed = request(alice, T.STORY_LIST_REQUEST,
                             {"owner_user_id": alice.actor, "section": "profile"}, "story_list_response")
            assert [row["story_id"] for row in listed["stories"]] == [own[2]]
            missing = request(alice, T.STORY_PHOTO_REQUEST,
                              {"story_id": own[0], "mark_viewed": False}, "error")
            assert missing["code"] == "unknown_message"
        second_pid = second.pid
    assert second.poll() is not None
    return {"passed": True, "actual_public_cli": True, "storage": storage,
            "first_pid": first_pid, "replacement_pid": second_pid, "both_owned_processes_stopped": True}


def verify_receipt_bounds(root: Path) -> dict:
    app = ServerApplication(state_file=str(root / "bounded.json"))
    now = 1_000_000
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        identifier = publish(alice)
        features = app.state.account_features.get(alice.actor, {})
        app.state.account_features[alice.actor] = {**features, FEATURE_KEY: {
            f"{index:032x}": {"fingerprint": "1" * 64, "created_at_ms": now}
            for index in range(MAX_RECEIPTS_PER_ACCOUNT)
        }}
        payload = batch([identifier], "delete", "f" * 32)
        with patch.object(app.stories_service, "_clock", return_value=now / 1000):
            reject(app, alice, payload, "rate_limited")
        with patch.object(app.stories_service, "_clock", return_value=(now + RECEIPT_TTL_MS + 1) / 1000):
            acknowledge(alice, payload)
        assert len(app.state.account_features[alice.actor][FEATURE_KEY]) == 1
    return {"passed": True, "validation_type": "fixture-only", "capacity": MAX_RECEIPTS_PER_ACCOUNT,
            "expired_entries_pruned_on_commit": True}


def verify_sdk(binary: Path, root: Path) -> list[dict]:
    photo = root / "sdk-photo.png"
    photo.write_bytes(png())
    rows = []
    for mode in ("happy", "drop", "rollback", "partial", "wrong-id", "wrong-owner", "wrong-operation",
                 "wrong-request", "duplicate", "wrong-type"):
        folder = root / ("sdk-" + mode)
        folder.mkdir()
        app = ServerApplication(db_file=str(folder / "service.sqlite3"), attachment_dir=str(folder / "media"))
        dispatch = app.dispatch
        original_save = app.state.save_runtime_state
        requests = []
        corrupted = []
        dropped = []

        def observed_dispatch(message: dict, **kwargs) -> dict:
            if message.get("type") == T.STORY_MANAGE_BATCH_REQUEST.value:
                requests.append(deepcopy(message.get("payload", {})))
            result = dispatch(message, **kwargs)
            if (mode in {"happy", "drop", "rollback"} or corrupted
                    or result.get("type") != T.STORY_MANAGE_BATCH_RESPONSE.value):
                return result
            result = deepcopy(result)
            payload = result["payload"]
            if mode == "partial":
                payload["managed_story_ids"] = payload["managed_story_ids"][:1]
            elif mode == "wrong-id":
                other = next(story.story_id for story in app.state.stories.values()
                             if story.owner_user_id == "u_alice")
                payload["managed_story_ids"] = [payload["managed_story_ids"][0], other]
            elif mode == "wrong-owner":
                payload["owner_user_id"] = "u_bob"
            elif mode == "wrong-operation":
                payload["operation"] = "add_to_profile"
            elif mode == "wrong-request":
                payload["request_id"] = "not-the-committed-request"
            elif mode == "duplicate":
                payload["managed_story_ids"] = [payload["managed_story_ids"][0]] * 2
            else:
                payload["managed_story_ids"] = True
            corrupted.append(True)
            return result

        def rollback_save() -> None:
            if requests and not corrupted and all(value not in app.state.stories for value in requests[-1]["story_ids"]):
                corrupted.append(True)
                raise OSError("Owned SDK staged save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "drop":
                dropped = drop_first_reply(server,
                    lambda envelope: envelope.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value, "request_id")

        with patch.object(app, "dispatch", side_effect=observed_dispatch), \
                (patch.object(app.state, "save_runtime_state", side_effect=rollback_save)
                 if mode == "rollback" else nullcontext()), local_server(app, configure) as endpoint:
            result = subprocess.run([str(binary.resolve()), endpoint[0], str(endpoint[1]), str(photo), mode],
                cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
        (folder / "original-sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (mode, result.returncode)
        assert "[ok] actual Core Story batch " + mode in result.stdout, mode
        assert len([story for story in app.state.stories.values() if story.owner_user_id == "u_alice"]) == 1
        if mode == "happy":
            assert len(requests) == 4, "Invalid Core selections reached the service or a required operation was omitted"
        else:
            assert len(requests) == 2 and requests[0] == requests[1], "Uncertain SDK retry lost its exact intent"
            assert len(dropped if mode == "drop" else corrupted) == 1
        rows.append({"mode": mode, "passed": True, "exit": result.returncode, "requests": len(requests)})
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--pg-dsn", help="Owned PostgreSQL parent; creates and cleans an isolated schema")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.binary and not args.binary.is_file():
        parser.error("--binary must identify the actual built Story management SDK executable")
    with tempfile.TemporaryDirectory(prefix="story-management-") as temporary:
        root = Path(temporary)
        evidence = args.evidence_dir.resolve() if args.evidence_dir else root / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        component = {}
        processes = []
        for kind in ("json", "sqlite"):
            component[kind] = verify_component(
                {"state_file" if kind == "json" else "db_file": str(root / ("component." + kind))},
                root / ("media-" + kind))
            processes.append(verify_cli_restart(root / ("cli-" + kind), evidence, kind))
            print("[ok] actual TCP " + kind + " atomic Story permission/album/rollback/retry and public CLI process restart", flush=True)
        bounds = verify_receipt_bounds(root)
        print("[ok] fixture-only bounded receipt capacity and expiry", flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as scoped_dsn:
                component["postgres"] = verify_component({"pg_dsn": scoped_dsn}, root / "media-postgres")
            print("[ok] actual TCP physical PostgreSQL Story management/reload; owned schema cleaned", flush=True)
        else:
            print("[unverified] physical PostgreSQL not requested; use --pg-dsn", flush=True)
        sdk = verify_sdk(args.binary, evidence) if args.binary else []
        if not args.binary:
            print("[unverified] compiled Core not requested; use --binary", flush=True)
        (evidence / "verification.json").write_text(json.dumps({
            "passed": True, "component": component, "public_cli_process_restarts": processes,
            "receipt_bounds": bounds, "sdk": sdk, "physical_postgresql": bool(args.pg_dsn),
            "boundary": "Requested real API/storage/process paths only. Fault/clock/malformed controls are explicit fixtures. No complete native UI, top-pin/full Story/system/install or stage acceptance.",
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] requested real Story management checks passed", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
