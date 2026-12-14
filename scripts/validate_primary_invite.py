"""Verify manager-specific primary invitations through real TCP and durable state."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from dataclasses import asdict, replace
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def request(peer: Peer, operation: MessageType, payload: dict, expected: str) -> dict:
    response = peer.request(operation, payload)
    assert response["type"] == expected, (operation, response["type"])
    return response["payload"]


def rejected(peer: Peer, operation: MessageType, payload: dict, code: str) -> None:
    result = request(peer, operation, payload, "error")
    assert result["code"] == code, (operation, result["code"])


def check_storage(label: str, **storage) -> dict:
    app = ServerApplication(**storage)
    guest_id = app.auth_service.register(username="primary_guest", password="primary_guest_pw",
        display_name="Primary Guest", device_id="primary-guest")["user_id"]
    primary = MessageType.INVITE_LINK_PRIMARY_REQUEST
    create = MessageType.INVITE_LINK_CREATE_REQUEST
    revoke = MessageType.INVITE_LINK_REVOKE_REQUEST
    redeem = MessageType.INVITE_LINK_REDEEM_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as admin, Peer(endpoint) as guest:
        owner.login("alice")
        admin.login("bob")
        guest.login("primary_guest")
        channel = request(owner, MessageType.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Primary invitation " + label}, "conversation_updated")
        identifier = channel["conversation_id"]
        target = {"conversation_id": identifier}
        record = app.state.conversations[identifier]
        unauthenticated = owner.request(primary, target, credential="", actor="u_alice")
        assert unauthenticated["type"] == "error" and unauthenticated["payload"]["code"] == "invalid_session"
        forged = admin.request(primary, target, actor="u_alice")
        assert forged["type"] == "error" and forged["payload"]["code"] == "session_actor_mismatch"
        assert not record.invite_links
        rejected(admin, primary, target, "conversation_access_denied")
        rejected(guest, primary, target, "conversation_access_denied")
        for invalid in ("", None, True, [], {}, "x" * 1025):
            rejected(owner, primary, {"conversation_id": invalid}, "invalid_invite_policy")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned primary save fault")):
            rejected(owner, primary, target, "unknown")
        assert not record.invite_links
        first = request(owner, primary, target, "invite_link_primary_response")
        assert first["permanent"] is True and first["creator_user_id"] == "u_alice"
        assert first["approval_required"] is False and first["expires_at_ms"] == 0
        assert hashlib.sha256(first["token"].encode("ascii")).hexdigest() == first["invite_id"]
        assert request(owner, primary, target, "invite_link_primary_response") == first
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op saved state")):
            assert asdict(app.chat_service.ensure_primary_invite_link(identifier, "u_alice")) == first
        ordinary = request(owner, create, target, "invite_link_create_response")
        assert ordinary["invite_id"] != first["invite_id"]
        assert not record.invite_links[ordinary["invite_id"]].permanent_token
        assert ordinary["token"] not in json.dumps(app.state._runtime_payload())
        assert first["token"] in json.dumps(app.state._runtime_payload())
        print("[ok ]", label, "actual primary authority, rollback, stable no-op and ordinary hash-only isolation")

        request(owner, MessageType.CONVERSATION_ADD_PARTICIPANT,
            {**target, "user_id": "u_bob"}, "conversation_updated")
        rejected(admin, primary, target, "conversation_permission_denied")
        request(owner, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST,
            {**target, "target_user_id": "u_bob", "role": "admin"}, "conversation_updated")
        second = request(admin, primary, {**target, "creator_user_id": "u_alice"}, "invite_link_primary_response")
        assert second["creator_user_id"] == "u_bob" and second["token"] != first["token"]
        assert request(owner, primary, target, "invite_link_primary_response") == first
        for peer in (owner, admin):
            links = request(peer, MessageType.INVITE_LINK_LIST_REQUEST, target, "invite_link_list_response")
            assert len(links["links"]) == 3
            assert all(set(link) == {"invite_id", "approval_required", "expires_at_ms"} for link in links["links"])
            for operation, expected in ((MessageType.CONVERSATION_SYNC, "conversation_sync"),
                                        (MessageType.ACCOUNT_EXPORT_REQUEST, "account_export_response")):
                public = json.dumps(request(peer, operation, {}, expected))
                assert first["token"] not in public and second["token"] not in public
        print("[ok ]", label, "per-manager primary identity, member ACL and list/sync/export privacy")

        before = deepcopy(record.invite_links)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned primary revoke fault")):
            rejected(owner, revoke, {**target, "invite_id": first["invite_id"]}, "unknown")
        assert record.invite_links == before
        request(owner, revoke, {**target, "invite_id": first["invite_id"]}, "invite_link_revoke_response")
        rejected(guest, redeem, {"token": first["token"]}, "invite_invalid_or_expired")
        fresh = request(owner, primary, target, "invite_link_primary_response")
        assert fresh["token"] != first["token"] and fresh["invite_id"] != first["invite_id"]
        joined = request(guest, redeem, {"token": fresh["token"]}, "invite_link_redeem_response")
        assert joined["status"] == "joined" and guest_id in record.participant_user_ids
        assert request(owner, primary, target, "invite_link_primary_response") == fresh
        print("[ok ]", label, "atomic revoke rollback, new primary identity and actual redemption")

        concurrent = request(owner, MessageType.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Concurrent primary " + label}, "conversation_updated")["conversation_id"]
        with ThreadPoolExecutor(max_workers=8) as workers:
            values = list(workers.map(lambda _: app.chat_service.ensure_primary_invite_link(concurrent, "u_alice"), range(16)))
        assert len({value.invite_id for value in values}) == 1
        assert len(app.state.conversations[concurrent].invite_links) == 1
        empty = request(owner, MessageType.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Collision primary " + label}, "conversation_updated")["conversation_id"]
        with patch("server.server.services.chat.secrets.token_urlsafe", return_value=fresh["token"][4:]) as entropy:
            rejected(owner, primary, {"conversation_id": empty}, "unknown")
            assert entropy.call_count == 8
        assert not app.state.conversations[empty].invite_links
        with patch("server.server.services.chat.secrets.token_urlsafe", side_effect=OSError("Owned entropy fault")):
            rejected(owner, primary, {"conversation_id": empty}, "unknown")
        saved = record.invite_links[fresh["invite_id"]]
        try:
            for invalid in (1, False, 0.0, None, "0"):
                record.invite_links[fresh["invite_id"]] = replace(saved, expires_at_ms=invalid)
                rejected(owner, primary, target, "unknown")
        finally:
            record.invite_links[fresh["invite_id"]] = saved
        print("[ok ]", label, "concurrent one-primary transaction, collision/entropy and corrupt-policy rejection")

        request(owner, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST,
            {**target, "target_user_id": "u_bob", "role": "member"}, "conversation_updated")
        rejected(admin, primary, target, "conversation_permission_denied")
        request(admin, MessageType.ACCOUNT_DELETE_REQUEST,
            {"password": "bob_pw", "two_fa_code": ""}, "account_delete_response")
        record = app.state.conversations[identifier]
        assert second["invite_id"] not in record.invite_links
        rejected(guest, redeem, {"token": second["token"]}, "invite_invalid_or_expired")
        assert ordinary["invite_id"] in record.invite_links and fresh["invite_id"] in record.invite_links
        print("[ok ]", label, "role loss denies retrieval and account deletion revokes only owned primary")

    if storage:
        restored = ServerApplication(**storage)
        assert asdict(restored.chat_service.ensure_primary_invite_link(identifier, "u_alice")) == fresh
        assert restored.state.conversations[identifier].invite_links == record.invite_links
        assert asdict(restored.chat_service.ensure_primary_invite_link(concurrent, "u_alice")) == asdict(values[0])
        print("[ok ]", label, "fresh service reconstruction preserves exact primary and ordinary records")
    return {"storage": label, "stable_primary": True, "ordinary_hash_only": True,
        "manager_acl": True, "privacy": True, "rollback": True, "revoke": True,
        "concurrent_requests": 16, "account_cleanup": True, "reload": bool(storage)}


def check_sdk(binary: Path, evidence: Path | None) -> dict:
    app = ServerApplication()
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        channel = request(owner, MessageType.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Portable primary SDK"}, "conversation_updated")["conversation_id"]

        def run(mode: str, name: str) -> None:
            result = subprocess.run([str(binary.resolve()), str(endpoint[1]), mode, channel],
                capture_output=True, text=True, timeout=30)
            if evidence:
                (evidence / ("sdk-" + name + ".log")).write_text(result.stdout + result.stderr)
            assert result.returncode == 0, (name, result.stderr[-1000:])

        run("read", "valid")
        records = app.state.conversations[channel].invite_links
        assert len(records) == 2 and sum(bool(link.permanent_token) for link in records.values()) == 1
        print("[ok ] portable SDK real primary/repeat/ordinary/revoke/new-identity/list")
        mutations = [("missing-" + key, key, None, True) for key in (
            "conversation_id", "creator_user_id", "invite_id", "token", "permanent",
            "approval_required", "expires_at_ms")]
        mutations.extend((name, key, value, False) for name, key, value in (
            ("foreign-creator", "creator_user_id", "u_bob"),
            ("null-creator", "creator_user_id", None),
            ("foreign-conversation", "conversation_id", "other-conversation"),
            ("numeric-conversation", "conversation_id", 42),
            ("invalid-id", "invite_id", "x" * 64),
            ("short-id", "invite_id", "a" * 63),
            ("wrong-token-prefix", "token", "bad_" + "a" * 32),
            ("unsafe-token", "token", "iv1_" + "+" * 32),
            ("long-token", "token", "iv1_" + "a" * 65536),
            ("not-permanent", "permanent", False),
            ("numeric-permanent", "permanent", 1),
            ("requires-approval", "approval_required", True),
            ("numeric-approval", "approval_required", 0),
            ("boolean-expiry", "expires_at_ms", False),
            ("expiring-primary", "expires_at_ms", 1),
            ("null-expiry", "expires_at_ms", None),
            ("string-expiry", "expires_at_ms", "0"),
        ))
        original = app.dispatch
        for name, key, value, remove in mutations:
            def malformed(message: dict, **keywords) -> dict:
                result = original(message, **keywords)
                if result.get("type") == "invite_link_primary_response":
                    if remove:
                        result["payload"].pop(key)
                    else:
                        result["payload"][key] = value
                return result

            with patch.object(app, "dispatch", side_effect=malformed):
                run("invalid", name)
        for wrong in ("type", "payload"):
            def malformed_envelope(message: dict, **keywords) -> dict:
                result = original(message, **keywords)
                if result.get("type") == "invite_link_primary_response":
                    if wrong == "type":
                        result["type"] = "invite_link_create_response"
                    else:
                        result["payload"] = []
                return result

            with patch.object(app, "dispatch", side_effect=malformed_envelope):
                run("invalid", "wrong-" + wrong)
        assert len(records) == 2
        print("[ok ] portable SDK rejected", len(mutations) + 2, "malformed primary responses")
        return {"sdk": str(binary), "real_path": True, "malformed": len(mutations) + 2}


def check_legacy_storage(label: str, path: Path) -> dict:
    storage = {"state_file" if label == "json" else "db_file": str(path)}
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        identifier = request(owner, MessageType.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Legacy invitation record"}, "conversation_updated")["conversation_id"]
        ordinary = request(owner, MessageType.INVITE_LINK_CREATE_REQUEST,
            {"conversation_id": identifier}, "invite_link_create_response")
    legacy = {ordinary["invite_id"]: {"approval_required": False, "expires_at_ms": 0}}
    if label == "json":
        payload = json.loads(path.read_text())
        stored = next(item for item in payload["conversations"] if item["conversation_id"] == identifier)
        stored["invite_links"] = legacy
        path.write_text(json.dumps(payload))
    else:
        connection = sqlite3.connect(path)
        try:
            with connection:
                connection.execute("UPDATE conversations SET invite_links_json=? WHERE conversation_id=?",
                    (json.dumps(legacy), identifier))
        finally:
            connection.close()
    restored = ServerApplication(**storage)
    record = restored.state.conversations[identifier].invite_links[ordinary["invite_id"]]
    assert record.creator_user_id == record.permanent_token == ""
    with local_server(restored) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as guest:
        owner.login("alice")
        guest.login("bob")
        target = {"conversation_id": identifier}
        primary = request(owner, MessageType.INVITE_LINK_PRIMARY_REQUEST, target, "invite_link_primary_response")
        assert primary["invite_id"] != ordinary["invite_id"] and primary["token"] != ordinary["token"]
        assert request(owner, MessageType.INVITE_LINK_PRIMARY_REQUEST, target, "invite_link_primary_response") == primary
        joined = request(guest, MessageType.INVITE_LINK_REDEEM_REQUEST,
            {"token": ordinary["token"]}, "invite_link_redeem_response")
        assert joined["status"] == "joined"
        assert len(restored.state.conversations[identifier].invite_links) == 2
        assert not record.permanent_token
    print("[ok ]", label, "legacy two-field invitation reload remains valid and is not recovered or promoted")
    return {"legacy_storage": label, "old_ordinary_redeemed": True, "distinct_primary": True}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--sdk", type=Path)
    args = parser.parse_args()
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
    proofs = [check_storage("memory")]
    with TemporaryDirectory(prefix="primary-invite-") as directory:
        root = Path(directory)
        proofs.append(check_storage("json", state_file=str(root / "state.json")))
        proofs.append(check_storage("sqlite", db_file=str(root / "state.sqlite")))
        proofs.append(check_legacy_storage("json", root / "legacy.json"))
        proofs.append(check_legacy_storage("sqlite", root / "legacy.sqlite"))
    if args.sdk:
        proofs.append(check_sdk(args.sdk, args.evidence_dir))
    if args.evidence_dir:
        (args.evidence_dir / "proof.json").write_text(json.dumps(proofs, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
