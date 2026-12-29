"""Real owner-private Stars reads; stored transaction rows are explicit test data."""

from __future__ import annotations

import argparse
from contextlib import ExitStack
from copy import deepcopy
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users, sign_in
from scripts.validate_conversation_calls import request
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def fixture_records(count: int = 123) -> list[dict]:
    records = []
    for index in range(count):
        incoming = index % 2 == 0
        records.append({
            "id": f"stored-{index:03d}", "transaction_id": f"owned-receipt-{index:03d}",
            "whole": index + 1 if incoming else -(index + 1), "nano": 0,
            "incoming": incoming, "created_at_ms": 1700000000000 + index,
            "title": "Stored transaction " + str(index), "description": "Owned test data\nLine two",
            "peer_id": "u_bob", "peer_name": "Bob", "status": "complete",
            "kind": "other", "origin": "peer", "can_copy_id": True,
        })
    records += [
        {"id": "stored-max", "transaction_id": "exact64-max", "whole": (1 << 63) - 1,
         "nano": 999999999, "incoming": True, "created_at_ms": 1700000001000,
         "title": "Exact incoming amount", "status": "pending", "origin": "api",
         "success_url": "https://receipts.example.invalid/owned"},
        {"id": "stored-min", "transaction_id": "exact64-min", "whole": -(1 << 63),
         "nano": 1, "incoming": False, "created_at_ms": 1700000001001,
         "title": "Exact outgoing amount", "status": "refunded", "kind": "refund"},
    ]
    return records


def install_fixture(app: ServerApplication, actor: str, records: list[dict], revision: int = 1) -> None:
    # Provision durable records through the service state solely for acceptance.
    # This is not a payment integration, production ingestion API or balance write.
    with app.state.account_settings_lock, app.state.persistence_guard():
        features = dict(app.state.account_features.get(actor, {}))
        features["stars_history"] = {"revision": revision, "entries": deepcopy(records)}
        app.state.account_features[actor] = features
        app.state.save_runtime_state()


def history(peer: Peer, **values: object) -> dict:
    return request(peer, MessageType.STARS_HISTORY_REQUEST, values, "stars_history_response")


def receipt(peer: Peer, identifier: str) -> dict:
    return request(peer, MessageType.STARS_RECEIPT_REQUEST, {"id": identifier}, "stars_receipt_response")


def error(peer: Peer, kind: MessageType, values: dict, code: str) -> None:
    result = request(peer, kind, values, "error")
    assert result["code"] == code, result.get("code")


def verify(storage: dict) -> None:
    app = ServerApplication(**storage)
    seed_users(app)
    records = fixture_records()
    with app.state.account_settings_lock:
        app.state.account_features.setdefault("u_alice", {}).update(
            premium=True, stars_balance=72, wallet_balance=17,
        )
    install_fixture(app, "u_alice", records)
    features_before = deepcopy(app.state.account_features)
    with local_server(app) as address, ExitStack() as stack:
        alice = stack.enter_context(Peer(address))
        bob = stack.enter_context(Peer(address))
        anonymous = stack.enter_context(Peer(address))
        sign_in(alice, "alice", "stars-reader-alice")
        sign_in(bob, "bob", "stars-reader-bob")
        denied = anonymous.request(MessageType.STARS_HISTORY_REQUEST, {})
        assert denied["type"] == "error"
        first = history(alice, limit=1)
        assert first["user_id"] == "u_alice" and first["has_incoming"] and first["has_outgoing"]
        assert first["entries"][0]["whole"] == str(-(1 << 63))
        assert first["entries"][0]["nano"] == 1
        assert first["next_cursor"] and not first["all_loaded"]
        second = history(alice, limit=1, cursor=first["next_cursor"])
        assert second["entries"][0]["whole"] == str((1 << 63) - 1)
        assert second["entries"][0]["nano"] == 999999999
        assert history(bob)["entries"] == []
        assert receipt(bob, "stored-max")["entry"] is None
        assert receipt(bob, "missing-record")["entry"] is None
        own = receipt(alice, "stored-max")
        assert own["entry"]["transaction_id"] == "exact64-max"
        assert own["account_scope"] == first["account_scope"]
        for name in ("all", "incoming", "outgoing"):
            collected = []
            cursor = ""
            while True:
                page = history(alice, filter=name, cursor=cursor, limit=17)
                assert page["revision"] == 1 and page["filter"] == name
                collected += page["entries"]
                if page["all_loaded"]:
                    assert not page["next_cursor"]
                    break
                cursor = page["next_cursor"]
            expected = [row for row in records if name == "all"
                        or row["incoming"] == (name == "incoming")]
            assert len(collected) == len(expected)
            assert len({row["id"] for row in collected}) == len(collected)
            assert [row["created_at_ms"] for row in collected] == sorted(
                (row["created_at_ms"] for row in expected), reverse=True,
            )
        for values in ({"filter": "other"}, {"filter": True}, {"limit": True}, {"limit": 0},
                       {"limit": 101}, {"cursor": []}, {"cursor": "x" * 1025},
                       {"user_id": "u_bob"}):
            error(alice, MessageType.STARS_HISTORY_REQUEST, values, "invalid_input_payload")
        error(alice, MessageType.STARS_RECEIPT_REQUEST, {"id": "", "user_id": "u_bob"},
              "invalid_input_payload")
        error(alice, MessageType.STARS_RECEIPT_REQUEST, {"id": True}, "invalid_input_payload")
        error(alice, MessageType.STARS_HISTORY_REQUEST, {"cursor": "bad cursor"},
              "stars_history_cursor_expired")
        error(bob, MessageType.STARS_HISTORY_REQUEST, {"cursor": first["next_cursor"]},
              "stars_history_cursor_expired")
        error(alice, MessageType.STARS_HISTORY_REQUEST,
              {"filter": "incoming", "cursor": first["next_cursor"]},
              "stars_history_cursor_expired")
        assert app.state.account_features == features_before, "Read changed owned account data"
        install_fixture(app, "u_alice", records, revision=2)
        error(alice, MessageType.STARS_HISTORY_REQUEST, {"cursor": first["next_cursor"]},
              "stars_history_cursor_expired")
        with app.state.account_settings_lock:
            saved = app.state.account_features["u_alice"]["stars_history"]
            invalid = deepcopy(saved)
            invalid["entries"][0]["whole"] = True
            app.state.account_features["u_alice"]["stars_history"] = invalid
        try:
            error(alice, MessageType.STARS_HISTORY_REQUEST, {}, "stars_history_unavailable")
            error(alice, MessageType.STARS_RECEIPT_REQUEST, {"id": "stored-max"},
                  "stars_history_unavailable")
        finally:
            with app.state.account_settings_lock:
                app.state.account_features["u_alice"]["stars_history"] = saved
        latest = history(alice, limit=1)
    reloaded = ServerApplication(**storage)
    assert reloaded.state.account_features["u_alice"]["stars_history"] == {
        "revision": 2, "entries": records,
    }
    assert reloaded.state.account_features["u_alice"]["stars_balance"] == 72
    assert reloaded.state.account_features["u_alice"]["wallet_balance"] == 17
    assert reloaded.state.account_features["u_alice"]["premium"] is True
    with local_server(reloaded) as address, Peer(address) as alice:
        sign_in(alice, "alice", "stars-reader-reload")
        assert history(alice)["revision"] == 2
        assert receipt(alice, "stored-max")["entry"]["whole"] == str((1 << 63) - 1)
        error(alice, MessageType.STARS_HISTORY_REQUEST, {"cursor": latest["next_cursor"]},
              "stars_history_cursor_expired")
    print("[ok] real TCP owner history/receipt, filters/pages/exact64, denied/malformed/cursor, read-only and reload")


def verify_sdk(binary: Path, folder: Path) -> None:
    modes = ("happy", "wrong-owner", "wrong-session", "bad-whole", "bad-direction",
             "duplicate-id", "bad-date", "wrong-receipt")
    for mode in modes:
        app = ServerApplication(db_file=str(folder / (mode + ".db")))
        seed_users(app)
        install_fixture(app, "u_alice", fixture_records())
        original = app.dispatch
        changed = []

        def dispatch(message, **kwargs):
            response = original(message, **kwargs)
            payload = response.get("payload", {})
            if response.get("type") == "stars_history_response" and mode != "wrong-receipt":
                if mode == "wrong-owner":
                    payload["user_id"] = "u_bob"
                elif mode == "wrong-session":
                    response["session_id"] = "wrong-owned-fixture-session"
                elif mode == "bad-whole" and payload["entries"]:
                    payload["entries"][0]["whole"] = 42
                elif mode == "bad-direction" and payload["entries"]:
                    payload["entries"][0]["incoming"] = True
                elif mode == "duplicate-id" and len(payload["entries"]) > 1:
                    payload["entries"][1]["id"] = payload["entries"][0]["id"]
                elif mode == "bad-date" and payload["entries"]:
                    payload["entries"][0]["created_at_ms"] = True
                if mode != "happy":
                    changed.append(mode)
            if response.get("type") == "stars_receipt_response" and mode == "wrong-receipt":
                payload["id"] = "wrong-owned-fixture-id"
                changed.append(mode)
            return response

        with local_server(app) as address, patch.object(app, "dispatch", side_effect=dispatch):
            subprocess.run([str(binary.resolve()), address[0], str(address[1]), mode],
                           check=True, timeout=60)
        assert bool(changed) == (mode != "happy")
        print("[ok] actual Qt-free SDK " + mode)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-exe", "--binary", dest="sdk_exe", type=Path)
    parser.add_argument("--postgres-dsn-file", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="stars-owned-reads-") as directory:
        root = Path(directory)
        for kind in ("json", "sqlite"):
            verify({"state_file" if kind == "json" else "db_file": str(root / ("state." + kind))})
        if args.postgres_dsn_file:
            verify({"pg_dsn": args.postgres_dsn_file.read_text(encoding="utf-8").strip()})
        if args.sdk_exe:
            verify_sdk(args.sdk_exe, root)
    print("Stars read checks passed; seeded records are fixtures, payment ingestion/native/full stages separate")


if __name__ == "__main__":
    main()
