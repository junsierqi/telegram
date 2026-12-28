"""Verify supplied invitation sources and delivery through actual owned services."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_primary_invite import rejected, request
from scripts.validate_server_entrypoint import cli_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def source_payload(invitation: dict) -> dict:
    return {key: invitation[key] for key in ("conversation_id", "invite_id", "token")}


def verify_source(owner: Peer, invitation: dict, permanent: bool) -> dict:
    result = request(owner, T.INVITE_LINK_SOURCE_REQUEST, source_payload(invitation),
        "invite_link_source_response")
    assert result == {**source_payload(invitation), "url": "telegram-like://join/" + invitation["token"],
        "approval_required": invitation["approval_required"], "expires_at_ms": invitation["expires_at_ms"],
        "permanent": permanent}
    return result


def verify_storage(storage: dict) -> dict:
    app = ServerApplication(**storage)
    member = app.auth_service.register(username="invitation_source_member", password="member_pw",
        display_name="Owned initial group member", device_id="invitation-source-member")["user_id"]
    invitations = []
    delivered = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob:
        owner.login("alice")
        bob.login("bob")
        for kind in ("group", "channel"):
            peer = request(owner, T.CONVERSATION_CREATE,
                {"peer_kind": kind, "title": "Owned supplied invitation " + kind,
                 "participant_user_ids": [member] if kind == "group" else []}, "conversation_updated")
            identifier = peer["conversation_id"]
            target = {"conversation_id": identifier}
            ordinary = request(owner, T.INVITE_LINK_CREATE_REQUEST,
                {**target, "approval_required": True}, "invite_link_create_response")
            primary = request(owner, T.INVITE_LINK_PRIMARY_REQUEST, target, "invite_link_primary_response")
            record = app.state.conversations[identifier]
            before = deepcopy(record)
            with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Source read saved state")):
                for invitation, permanent in ((ordinary, False), (primary, True)):
                    for _ in range(3):
                        verify_source(owner, invitation, permanent)
            assert record == before
            assert ordinary["token"] not in json.dumps(app.state._runtime_payload())
            for invitation in (ordinary, primary):
                payload = source_payload(invitation)
                for key, value in (("token", "iv1_" + "a" * 32), ("invite_id", "0" * 64),
                                   ("token", True), ("token", []), ("token", invitation["token"] + "?x")):
                    rejected(owner, T.INVITE_LINK_SOURCE_REQUEST, {**payload, key: value},
                        "invite_invalid_or_expired")
                rejected(bob, T.INVITE_LINK_SOURCE_REQUEST, payload, "conversation_access_denied")
                for credential, actor, code in (("", "u_alice", "invalid_session"),
                                                (None, "u_bob", "session_actor_mismatch")):
                    response = owner.request(T.INVITE_LINK_SOURCE_REQUEST, payload,
                        **({"credential": credential} if credential is not None else {}), actor=actor)
                    assert response["type"] == "error" and response["payload"]["code"] == code
            for invalid in ("", None, [], True, "x" * 1025, "bad\0peer"):
                rejected(owner, T.INVITE_LINK_SOURCE_REQUEST,
                    {**source_payload(ordinary), "conversation_id": invalid}, "invalid_invite_policy")
            rows = request(owner, T.INVITE_LINK_LIST_REQUEST, target, "invite_link_list_response")["links"]
            assert all(set(row) == {"invite_id", "approval_required", "expires_at_ms"} for row in rows)
            for operation, expected in ((T.CONVERSATION_SYNC, "conversation_sync"),
                                        (T.ACCOUNT_EXPORT_REQUEST, "account_export_response")):
                public = json.dumps(request(owner, operation, {}, expected))
                assert all(invitation["token"] not in public for invitation in (ordinary, primary))
            request(owner, T.CONVERSATION_ADD_PARTICIPANT, {**target, "user_id": "u_bob"}, "conversation_updated")
            rejected(bob, T.INVITE_LINK_SOURCE_REQUEST, source_payload(ordinary), "conversation_permission_denied")
            request(owner, T.CONVERSATION_ROLE_UPDATE_REQUEST,
                {**target, "target_user_id": "u_bob", "role": "admin"}, "conversation_updated")
            verify_source(bob, ordinary, False)
            request(owner, T.CONVERSATION_ROLE_UPDATE_REQUEST,
                {**target, "target_user_id": "u_bob", "role": "member"}, "conversation_updated")
            rejected(bob, T.INVITE_LINK_SOURCE_REQUEST, source_payload(ordinary), "conversation_permission_denied")
            request(owner, T.CONVERSATION_REMOVE_PARTICIPANT, {**target, "user_id": "u_bob"}, "conversation_updated")
            text = "telegram-like://join/" + ordinary["token"] + "\n\U0001f680Hello"
            formatting = {"spans": [{"offset": len("telegram-like://join/" + ordinary["token"]) + 3,
                "length": 5, "tags": "**"}], "blocks": []}
            message = request(owner, T.MESSAGE_SEND_FORMATTED, {"conversation_id": "conv_alice_bob",
                "request_id": "owned-invitation-" + kind, "text": text, "formatting": formatting,
                "clear_draft": False}, "message_deliver")
            delivered.append(message["message_id"])
            assert "u_bob" not in record.participant_user_ids and not record.join_requests
            joined = request(bob, T.INVITE_LINK_REDEEM_REQUEST, {"token": ordinary["token"]}, "invite_link_redeem_response")
            assert joined["status"] == "pending" and "u_bob" in record.join_requests
            request(owner, T.JOIN_REQUEST_RESOLVE_REQUEST,
                {**target, "user_id": "u_bob", "approved": True}, "join_request_resolve_response")
            assert "u_bob" in record.participant_user_ids and not record.join_requests
            expiring = request(owner, T.INVITE_LINK_CREATE_REQUEST,
                {**target, "expires_at_ms": app.chat_service._now_ms() + 100000}, "invite_link_create_response")
            with patch.object(app.chat_service, "_now_ms", return_value=expiring["expires_at_ms"]):
                rejected(owner, T.INVITE_LINK_SOURCE_REQUEST, source_payload(expiring), "invite_invalid_or_expired")
            request(owner, T.INVITE_LINK_REVOKE_REQUEST,
                {**target, "invite_id": expiring["invite_id"]}, "invite_link_revoke_response")
            rejected(owner, T.INVITE_LINK_SOURCE_REQUEST, source_payload(expiring), "invite_invalid_or_expired")
            invitations.append((ordinary, primary))
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        for ordinary, primary in invitations:
            verify_source(owner, ordinary, False)
            verify_source(owner, primary, True)
            record = restored.state.conversations[ordinary["conversation_id"]]
            assert "u_bob" in record.participant_user_ids and not record.join_requests
            assert record.invite_links[ordinary["invite_id"]].permanent_token == ""
        snapshot = request(owner, T.CONVERSATION_SYNC, {}, "conversation_sync")
        history = next(row for row in snapshot["conversations"]
            if row["conversation_id"] == "conv_alice_bob")
        assert set(delivered).issubset({row["message_id"] for row in history["messages"]})
    return {"groups_channels": 2, "read_only": True, "privacy": True, "authority": True,
        "delivered": delivered, "receiver_approval": True, "reload": True}


def run_sdk(binary: Path, evidence: Path) -> list[dict]:
    app = ServerApplication()
    rows = []
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        identifier = request(owner, T.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Portable supplied invitation"}, "conversation_updated")["conversation_id"]
        original = app.dispatch
        mutations = [("actual", None, None)]
        mutations += [("missing-" + key, key, None) for key in (
            "conversation_id", "invite_id", "token", "url", "approval_required", "expires_at_ms", "permanent")]
        mutations += [(name, key, value) for name, key, value in (
            ("actor", "actor_user_id", "u_bob"), ("session", "session_id", "other-session"),
            ("conversation", "conversation_id", "foreign"), ("id", "invite_id", "0" * 64),
            ("token", "token", "iv1_" + "a" * 32), ("url-query", "url", "telegram-like://join/iv1_" + "a" * 32 + "?x"),
            ("approval-type", "approval_required", 0), ("permanent-type", "permanent", 1),
            ("expiry-type", "expires_at_ms", False), ("expiry-fraction", "expires_at_ms", .5),
            ("expiry-negative", "expires_at_ms", -1), ("expiry-overflow", "expires_at_ms", 2**63),
            ("primary-policy", "approval_required", True), ("payload", "$payload", []),
            ("wrong-type", "$type", "invite_link_create_response"), ("old", "$type", "error"))]
        for name, key, value in mutations:
            def dispatch(message: dict, **kwargs) -> dict:
                response = original(message, **kwargs)
                if message.get("type") != T.INVITE_LINK_SOURCE_REQUEST.value or key is None:
                    return response
                response = deepcopy(response)
                if name == "old":
                    response["type"] = "error"
                    response["payload"] = {"code": "unknown_message_type", "message": "Old service fixture"}
                elif key.startswith("$"):
                    response[key[1:]] = value
                elif key in ("actor_user_id", "session_id"):
                    response[key] = value
                elif name.startswith("missing-"):
                    response["payload"].pop(key)
                else:
                    response["payload"][key] = value
                return response
            with patch.object(app, "dispatch", side_effect=dispatch):
                mode = "source-read" if name == "actual" else "source-old" if name == "old" else "source-invalid"
                result = subprocess.run([str(binary.resolve()), str(endpoint[1]), mode, identifier],
                    cwd=ROOT, capture_output=True, text=True, encoding="utf-8", timeout=30)
            (evidence / ("sdk-" + name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
            rows.append({"name": name, "exit": result.returncode})
            (evidence / "sdk-progress.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
            assert result.returncode == 0, (name, result.stdout, result.stderr)
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk-binary", "--binary", dest="sdk_binary", type=Path)
    parser.add_argument("--pg-dsn", default="")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    evidence = (args.evidence_dir or Path(tempfile.mkdtemp(prefix="invitation-source-evidence-"))).resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    results = {}
    with tempfile.TemporaryDirectory(prefix="invitation-source-") as temporary:
        root = Path(temporary)
        for kind in ("json", "sqlite"):
            results[kind] = verify_storage({"state_file" if kind == "json" else "db_file": str(root / kind)})
            cli_root = root / ("cli-" + kind)
            cli_root.mkdir()
            storage = {"state_file" if kind == "json" else "db_file": str(cli_root /
                ("state.json" if kind == "json" else "state.sqlite3"))}
            app = ServerApplication(**storage)
            with local_server(app) as endpoint, Peer(endpoint) as owner:
                owner.login("alice")
                identifier = request(owner, T.CONVERSATION_CREATE,
                    {"peer_kind": "channel", "title": "CLI source"}, "conversation_updated")["conversation_id"]
                ordinary = request(owner, T.INVITE_LINK_CREATE_REQUEST,
                    {"conversation_id": identifier}, "invite_link_create_response")
            with cli_server(cli_root, evidence, "invitation-" + kind, kind, None) as (_, endpoint):
                with Peer(endpoint) as owner:
                    owner.login("alice")
                    verify_source(owner, ordinary, False)
            results[kind]["cli"] = True
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema
            with disposable_pg_schema(args.pg_dsn) as dsn:
                results["postgres"] = verify_storage({"pg_dsn": dsn})
        if args.sdk_binary:
            results["sdk"] = run_sdk(args.sdk_binary, evidence)
    (evidence / "proof.json").write_text(json.dumps({"passed": True, "results": results,
        "sdk_skipped": args.sdk_binary is None, "postgres_skipped": not args.pg_dsn,
        "boundary": "Actual owned service and optional compiled Core; native/page/platform/stages separate."},
        indent=2), encoding="utf-8")
    print("[ok] actual supplied invitation source/delivery/authority/privacy/receiver/restart/CLI")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
