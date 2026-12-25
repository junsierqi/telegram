"""Verify authenticated profile Story pins, paging and durable atomic cleanup.

Rollback and reply loss use named owned fixtures; TCP, public CLI processes,
permissions and JSON/SQLite/PostgreSQL persistence use the real service.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import sys
import subprocess
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_story_management import acknowledge, batch, domain_state, publish, reject, request
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def profile(peer: Peer, owner: str = "u_alice", before: str = "") -> dict:
    return request(peer, T.STORY_LIST_REQUEST,
                   {"owner_user_id": owner, "section": "profile", "before": before}, "story_list_response")


def pin_order(app: ServerApplication, ids: list[str]) -> list[str]:
    return sorted(ids, key=lambda value: (app.state.stories[value].publication_order, value), reverse=True)


def verify_component(storage: dict, media: Path) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        ids = [publish(alice, audience="only_me" if index == 0 else "public") for index in range(54)]
        foreign = publish(bob)
        original = []
        cursor = ""
        while True:
            page = profile(alice, before=cursor)
            assert page["pin_limit"] == 3 and page["pinned_count"] == 0
            original.extend(row["story_id"] for row in page["stories"])
            if not page["next_before"]:
                break
            cursor = page["next_before"]
        assert len(original) == len(set(original)) == 54
        boundaries = deepcopy((app.state.story_read_boundaries, app.state.story_source_orders))
        selected = ids[:2]
        intent = batch(selected, "pin_to_top")
        with Peer(endpoint) as guest:
            reject(app, guest, intent, "invalid_session")
        reject(app, bob, intent, "unknown_message")
        reject(app, alice, batch([ids[0], foreign], "pin_to_top"), "unknown_message")
        reject(app, alice, batch([ids[0], "story_" + "0" * 32], "pin_to_top"), "unknown_message")
        for values in ([], [ids[0], ids[0]], [ids[0]] * 101, [True]):
            reject(app, alice, batch(values, "pin_to_top"), "invalid_input_payload")
        acknowledge(alice, intent)
        expected = pin_order(app, selected)
        first = profile(alice)
        assert first["pinned_count"] == 2 and len(first["stories"]) == 50
        assert [row["story_id"] for row in first["stories"][:2]] == expected
        assert all(row["pinned_to_top"] for row in first["stories"][:2])
        second = profile(alice, before=first["next_before"])
        ordered = [row["story_id"] for row in first["stories"] + second["stories"]]
        assert ordered == expected + [value for value in original if value not in selected]
        assert len(set(ordered)) == 54 and not second["next_before"]
        # Old natural cursors remain valid and never re-emit first-page pins.
        legacy_tail = profile(alice, before=cursor)
        assert not set(selected).intersection(row["story_id"] for row in legacy_tail["stories"])
        public = profile(bob)
        assert "pin_limit" not in public and "pinned_count" not in public
        assert ids[0] not in {row["story_id"] for row in public["stories"]}
        assert public["stories"][0]["story_id"] == ids[1]
        before = domain_state(app)
        acknowledge(alice, intent)
        assert domain_state(app) == before, "Replayed pin changed persistent state"
        reject(app, alice, {**intent, "operation": "unpin_from_top"}, "invalid_input_payload")
        acknowledge(alice, batch([ids[2]], "pin_to_top"))
        expected = [ids[2]] + expected
        assert [row["story_id"] for row in profile(alice)["stories"][:3]] == expected
        reject(app, alice, batch([ids[3]], "pin_to_top"), "invalid_input_payload")
        # Even idempotent pin and unpin calls remain bounded, authenticated receipts.
        acknowledge(alice, batch([ids[2]], "pin_to_top"))
        acknowledge(alice, batch([ids[1]], "unpin_from_top"))
        expected.remove(ids[1])
        before = domain_state(app)
        failed = batch([ids[3]], "pin_to_top")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned pin save failure")):
            result = request(alice, T.STORY_MANAGE_BATCH_REQUEST, failed, "error")
            assert result["code"] == "unknown"
        assert domain_state(app) == before, "Failed save retained pin or receipt"
        acknowledge(alice, failed)
        expected = [ids[3]] + expected
        # Both existing single APIs and batch APIs clean up pins in their transaction.
        request(alice, T.STORY_MANAGE_REQUEST,
                {"story_id": ids[3], "operation": "remove_from_profile"}, "story_updated")
        expected.remove(ids[3])
        reject(app, alice, batch([ids[3]], "pin_to_top"), "invalid_input_payload")
        acknowledge(alice, batch([ids[2]], "delete"))
        expected.remove(ids[2])
        assert app.state.account_features["u_alice"]["story_profile_pins"] == expected
        assert (app.state.story_read_boundaries, app.state.story_source_orders) == boundaries
        app.state.save_runtime_state()
    restored = ServerApplication(**storage, attachment_dir=str(media))
    assert restored.state.account_features["u_alice"]["story_profile_pins"] == expected
    assert restored.state.story_source_orders == app.state.story_source_orders
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        first = profile(alice)
        assert first["stories"][0]["story_id"] == expected[0]
        acknowledge(alice, batch(expected, "unpin_from_top"))
        assert profile(alice)["pinned_count"] == 0
    return {"passed": True, "publications": 55, "profile_rows": 54, "limit": 3,
            "privacy": True, "old_cursor": True, "rollback": True, "reloaded": True}


def verify_cli_restart(folder: Path, evidence: Path, kind: str) -> dict:
    folder.mkdir()
    with cli_server(folder, evidence, kind + "-pins-before", kind, None) as (first, endpoint), Peer(endpoint) as alice:
        first_pid = first.pid
        alice.login("alice")
        ids = [publish(alice) for _ in range(3)]
        intent = batch(ids[:2], "pin_to_top")
        acknowledge(alice, intent)
        expected = [row["story_id"] for row in profile(alice)["stories"]]
    assert first.poll() is not None
    with cli_server(folder, evidence, kind + "-pins-after", kind, None) as (second, endpoint), Peer(endpoint) as alice:
        assert second.pid != first_pid
        alice.login("alice")
        assert [row["story_id"] for row in profile(alice)["stories"]] == expected
        acknowledge(alice, intent)
        acknowledge(alice, batch(ids[:2], "unpin_from_top"))
        assert profile(alice)["pinned_count"] == 0
    assert second.poll() is not None
    return {"storage": kind, "replacement_process": True, "durable_replay": True,
            "first_pid": first_pid, "replacement_pid": second.pid, "both_owned_processes_stopped": True}


def verify_dropped_reply(folder: Path) -> dict:
    app = ServerApplication(db_file=str(folder / "drop.sqlite"))
    dropped = []

    def configure(server) -> None:
        nonlocal dropped
        dropped = drop_first_reply(server, lambda value: value.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value,
                                   "request_id")

    with local_server(app, configure) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        identifier = publish(alice)
        intent = batch([identifier], "pin_to_top")
        try:
            alice.request(T.STORY_MANAGE_BATCH_REQUEST, intent)
        except (ConnectionError, OSError, TimeoutError):
            pass
        else:
            raise AssertionError("Owned dropped pin ACK unexpectedly arrived")
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        acknowledge(alice, intent)
        assert profile(alice)["pinned_count"] == 1
    assert dropped == [intent["request_id"]]
    return {"passed": True, "dropped_reply_fixture": True, "same_intent_replayed": True}


def verify_sdk(binary: Path, evidence: Path) -> list[dict]:
    from scripts.validate_stories import png

    rows = []
    for mode in ("pin-happy", "pin-drop", "pin-rollback", "pin-partial", "pin-metadata"):
        folder = evidence / mode
        folder.mkdir()
        photo = folder / "owned-photo.png"
        photo.write_bytes(png())
        app = ServerApplication(db_file=str(folder / "state.sqlite"))
        original_dispatch = app.dispatch
        original_save = app.state.save_runtime_state
        requests = []
        faults = []
        dropped = []

        def observed_dispatch(message: dict, **kwargs) -> dict:
            is_pin = (message.get("type") == T.STORY_MANAGE_BATCH_REQUEST.value
                      and message.get("payload", {}).get("operation") == "pin_to_top")
            if is_pin:
                requests.append(deepcopy(message["payload"]))
            response = original_dispatch(message, **kwargs)
            if mode == "pin-partial" and is_pin and not faults:
                assert response["type"] == T.STORY_MANAGE_BATCH_RESPONSE.value
                response = deepcopy(response)
                response["payload"]["managed_story_ids"] = response["payload"]["managed_story_ids"][:1]
                faults.append("partial-ack")
            if (mode == "pin-metadata" and requests and not faults
                    and response.get("type") == "story_list_response"):
                response = deepcopy(response)
                response["payload"]["pin_limit"] = True
                faults.append("wrong-typed-pin-limit")
            return response

        def failed_save() -> None:
            if (mode == "pin-rollback" and not faults
                    and app.state.account_features.get("u_alice", {}).get("story_profile_pins")):
                faults.append("staged-pin-save")
                raise OSError("Owned SDK pin save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "pin-drop":
                dropped = drop_first_reply(server,
                    lambda value: value.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value, "request_id")

        with patch.object(app, "dispatch", side_effect=observed_dispatch), \
                patch.object(app.state, "save_runtime_state", side_effect=failed_save), \
                local_server(app, configure) as endpoint:
            result = subprocess.run([str(binary.resolve()), endpoint[0], str(endpoint[1]), str(photo), mode],
                                    cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
        (folder / "original-sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (mode, result.returncode)
        if mode in {"pin-drop", "pin-rollback", "pin-partial"}:
            assert requests[0] == requests[1], "Uncertain pin retry changed its intent"
        assert len(faults) == int(mode in {"pin-rollback", "pin-partial", "pin-metadata"})
        assert len(dropped) == int(mode == "pin-drop")
        rows.append(dict(mode=mode, passed=True, exit=result.returncode, faults=faults))
        print("[ok] actual Qt-free SDK " + mode, flush=True)
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pg-dsn")
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-pins-") as temporary:
        root = Path(temporary)
        evidence = args.evidence_dir or root / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        components = {}
        processes = []
        for kind in ("json", "sqlite"):
            components[kind] = verify_component(
                {"state_file" if kind == "json" else "db_file": str(root / ("component." + kind))},
                root / ("media-" + kind))
            processes.append(verify_cli_restart(root / ("cli-" + kind), evidence, kind))
            print("[ok] actual " + kind + " Story pins/order/paging/privacy/atomiccleanup/rollback and publicCLI restart", flush=True)
        dropped = verify_dropped_reply(root)
        sdk = verify_sdk(args.binary, evidence) if args.binary else []
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema
            with disposable_pg_schema(args.pg_dsn) as dsn:
                components["postgres"] = verify_component({"pg_dsn": dsn}, root / "media-postgres")
        (evidence / "verification.json").write_text(json.dumps(dict(
            passed=True, components=components, public_cli_processes=processes, dropped_reply=dropped,
            physical_postgresql=bool(args.pg_dsn), compiled_core=bool(args.binary), sdk=sdk, native_ui=False,
            boundary="Real requested service paths only; named rollback/drop fixtures. No complete Story or stage acceptance."
        ), indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
