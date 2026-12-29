"""Owned real join-request authority, durability and portable SDK checks."""

from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from typing import Any
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def request(peer: Peer, operation: MessageType, data: dict, expected: str) -> dict:
    response = peer.request(operation, data)
    assert response["type"] == expected, (operation.value, response["type"])
    return response["payload"]


def rejected(peer: Peer, operation: MessageType, data: dict, code: str, **identity) -> None:
    response = peer.request(operation, data, **identity)
    assert response["type"] == "error" and response["payload"]["code"] == code


def make_fixture(app: ServerApplication, kind: str, *, owner: str = "alice",
                 manager: str = "alice", requesters: tuple[str, ...] = ("bob", "carol")) -> dict[str, Any]:
    users = seed_users(app)
    for name in requesters:
        if name not in users:
            existing = next((u for u in app.state.users.values() if u.login_username == name), None)
            users[name] = existing.user_id if existing else app.auth_service.register(
                username=name, password=name + "_pw", display_name=name.title(),
                device_id="owned-join-fixture-" + name,
            )["user_id"]
    members = [users[manager]] if manager != owner else []
    if kind == "group" and not members:
        members = [users["dana"]]
    dates: dict[str, int] = {}
    with local_server(app) as endpoint, Peer(endpoint) as creator:
        creator.login(owner)
        created = request(creator, MessageType.CONVERSATION_CREATE, {
            "peer_kind": kind, "title": "Owned join requests " + kind,
            "participant_user_ids": members,
        }, "conversation_updated")
        identifier = created["conversation_id"]
        target = {"conversation_id": identifier}
        if manager != owner:
            request(creator, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
                **target, "target_user_id": users[manager], "role": "admin",
            }, "conversation_updated")
        invitation = request(creator, MessageType.INVITE_LINK_CREATE_REQUEST,
            {**target, "approval_required": True}, "invite_link_create_response")
        for index, name in enumerate(requesters):
            dates[name] = 1_700_000_000_000 + index
            with Peer(endpoint) as applicant:
                applicant.login(name)
                with patch.object(app.chat_service, "_now_ms", return_value=dates[name]):
                    joined = request(applicant, MessageType.INVITE_LINK_REDEEM_REQUEST,
                        {"token": invitation["token"]}, "invite_link_redeem_response")
                assert joined["status"] == "pending"
    # The issued token stays in the caller's owned memory; never serialize this fixture wholesale.
    return dict(conversation_id=identifier, users=users, requested_at_ms=dates,
                token=invitation["token"], owner=owner, manager=manager, requesters=requesters)


def check_storage(label: str, kind: str, storage: dict[str, str]) -> dict:
    app = ServerApplication(**storage)
    fixture = make_fixture(app, kind)
    identifier = fixture["conversation_id"]
    target = {"conversation_id": identifier}
    users = fixture["users"]
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as applicant:
        owner.login("alice")
        applicant.login("bob")
        rejected(owner, MessageType.JOIN_REQUEST_LIST_REQUEST, target, "invalid_session",
                 credential="", actor="u_alice")
        rejected(applicant, MessageType.JOIN_REQUEST_LIST_REQUEST, target,
                 "session_actor_mismatch", actor="u_alice")
        rejected(applicant, MessageType.JOIN_REQUEST_LIST_REQUEST, target, "conversation_access_denied")
        listed = request(owner, MessageType.JOIN_REQUEST_LIST_REQUEST, target, "join_request_list_response")
        assert listed["conversation_id"] == identifier
        assert [r["user_id"] for r in listed["requests"]] == [users[n] for n in fixture["requesters"]]
        assert [r["requested_at_ms"] for r in listed["requests"]] == list(fixture["requested_at_ms"].values())
        record = app.state.conversations[identifier]
        before = deepcopy((record.join_requests, record.participant_user_ids, record.change_seq))
        decision = {**target, "user_id": users["bob"], "approved": True}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned join save failure")):
            rejected(owner, MessageType.JOIN_REQUEST_RESOLVE_REQUEST, decision, "unknown")
        assert (record.join_requests, record.participant_user_ids, record.change_seq) == before
        assert request(owner, MessageType.JOIN_REQUEST_LIST_REQUEST, target,
                       "join_request_list_response") == listed
        assert request(owner, MessageType.JOIN_REQUEST_RESOLVE_REQUEST, decision,
                       "join_request_resolve_response") == decision
        assert record.participant_user_ids.count(users["bob"]) == 1
        rejected(owner, MessageType.JOIN_REQUEST_RESOLVE_REQUEST, decision, "join_request_not_found")
        rejected(applicant, MessageType.JOIN_REQUEST_LIST_REQUEST, target, "conversation_permission_denied")
        request(owner, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST,
                {**target, "target_user_id": users["bob"], "role": "admin"}, "conversation_updated")
        remaining = request(applicant, MessageType.JOIN_REQUEST_LIST_REQUEST, target,
                            "join_request_list_response")
        assert [r["user_id"] for r in remaining["requests"]] == [users["carol"]]
        deny = {**target, "user_id": users["carol"], "approved": False}
        assert request(applicant, MessageType.JOIN_REQUEST_RESOLVE_REQUEST, deny,
                       "join_request_resolve_response") == deny
        assert users["carol"] not in record.participant_user_ids
        request(owner, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST,
                {**target, "target_user_id": users["bob"], "role": "member"}, "conversation_updated")
        rejected(applicant, MessageType.JOIN_REQUEST_LIST_REQUEST, target, "conversation_permission_denied")
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        assert request(owner, MessageType.JOIN_REQUEST_LIST_REQUEST, target,
                       "join_request_list_response")["requests"] == []
        record = restored.state.conversations[identifier]
        assert record.participant_user_ids.count(users["bob"]) == 1
        assert users["carol"] not in record.participant_user_ids
        assert record.roles.get(users["bob"], "member") == "member"
    return dict(storage=label, peer_kind=kind, owner_and_admin=True, private=True,
                rollback=True, approved_once=True, dismissed_without_membership=True,
                role_loss=True, durable_reload=True)


def corrupt(response: dict, mode: str) -> dict:
    result = deepcopy(response)
    data = result.get("payload", {})
    if mode.endswith("wrong-session"):
        result["session_id"] = "owned-other-session"
    elif mode.endswith("wrong-actor"):
        result["actor_user_id"] = "owned-other-actor"
    elif mode.endswith("wrong-peer"):
        data["conversation_id"] = "owned-other-conversation"
    elif mode.endswith("missing-payload"):
        result.pop("payload", None)
    elif mode == "read-missing-array":
        data.pop("requests")
    elif mode == "read-invalid-row":
        data["requests"][1] = None
    elif mode == "read-duplicate-user":
        data["requests"].append(deepcopy(data["requests"][0]))
    elif mode == "read-missing-user":
        data["requests"][0].pop("user_id")
    elif mode == "read-wrong-name":
        data["requests"][0]["display_name"] = []
    elif mode == "read-fractional-date":
        data["requests"][0]["requested_at_ms"] = 1.5
    elif mode == "read-negative-date":
        data["requests"][0]["requested_at_ms"] = -1
    elif mode == "read-large-date":
        data["requests"][0]["requested_at_ms"] = 1e30
    elif mode == "read-optional-name":
        data["requests"][0].pop("display_name")
    elif mode == "resolve-wrong-user":
        data["user_id"] = "owned-other-requester"
    elif mode == "resolve-wrong-decision":
        data["approved"] = not data["approved"]
    elif mode == "resolve-decision-type":
        data["approved"] = "true"
    elif mode == "resolve-missing-decision":
        data.pop("approved")
    else:
        raise AssertionError("Unknown owned response control")
    return result


def check_sdk(binary: Path, evidence: Path) -> list[dict]:
    controls = ["read-wrong-session", "read-wrong-actor", "read-wrong-peer", "read-missing-payload",
                "read-missing-array", "read-invalid-row", "read-duplicate-user", "read-missing-user",
                "read-wrong-name", "read-fractional-date", "read-negative-date", "read-large-date",
                "resolve-wrong-session", "resolve-wrong-actor", "resolve-wrong-peer", "resolve-missing-payload",
                "resolve-wrong-user", "resolve-wrong-decision", "resolve-decision-type", "resolve-missing-decision"]
    rows = []
    for mode in ["read", "approve", "dismiss", "read-optional-name", "read-error", "resolve-error",
                 "resolve-missing", *controls]:
        app = ServerApplication()
        fixture = make_fixture(app, "channel")
        target = fixture["users"]["bob"]
        conversation = fixture["conversation_id"]
        if mode in ("read-error", "resolve-error"):
            conversation = "owned-missing-conversation"
        if mode == "resolve-missing":
            target = fixture["users"]["dana"]
        original = app.dispatch
        expected_type = "join_request_list_request" if mode.startswith("read") else "join_request_resolve_request"

        def dispatch(message: dict, **kwargs) -> dict:
            response = original(message, **kwargs)
            if (mode in controls or mode == "read-optional-name") and message.get("type") == expected_type:
                assert response["type"] != "error", "Owned response control did not reach a canonical reply"
                return corrupt(response, mode)
            return response

        cli_mode = ("read-invalid" if mode.startswith("read") else "resolve-invalid") if mode in controls else mode
        if mode == "read-optional-name":
            cli_mode = "read"
        name = "" if mode == "read-optional-name" else app.state.users[fixture["users"]["bob"]].display_name
        with patch.object(app, "dispatch", side_effect=dispatch), local_server(app) as endpoint:
            command = [str(binary), str(endpoint[1]), cli_mode, conversation, target,
                       str(fixture["requested_at_ms"]["bob"]), name]
            log = evidence / (mode + ".log")
            with log.open("x", encoding="utf-8") as stream:
                completed = subprocess.run(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT, timeout=30)
        assert completed.returncode == 0, "Owned SDK case failed: " + mode
        rows.append(dict(case=mode, passed=True, log_sha256=hashlib.sha256(log.read_bytes()).hexdigest()))
    return rows


def owned_postgres(path: Path) -> dict[str, str]:
    import psycopg
    from psycopg.conninfo import conninfo_to_dict

    dsn = path.read_text(encoding="utf-8").strip()
    assert conninfo_to_dict(dsn).get("host") == "127.0.0.1"
    expected = Path(os.environ["OWNED_PG_DATA_DIRECTORY"]).resolve()
    assert expected.is_relative_to(ROOT.resolve())
    with psycopg.connect(dsn) as connection:
        actual, version = connection.execute(
            "SELECT current_setting('data_directory'), current_setting('server_version_num')::integer"
        ).fetchone()
    assert Path(actual).resolve() == expected and version // 10000 == 16
    return {"pg_dsn": dsn}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", "--sdk-exe", dest="binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--postgres-dsn-file", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="owned-join-requests-") as directory:
        temporary = Path(directory)
        evidence = args.evidence_dir or temporary / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        rows = []
        for kind in ("group", "channel"):
            rows.append(check_storage("json", kind, {"state_file": str(temporary / (kind + ".json"))}))
            rows.append(check_storage("sqlite", kind, {"db_file": str(temporary / (kind + ".sqlite"))}))
        if args.postgres_dsn_file:
            storage = owned_postgres(args.postgres_dsn_file)
            rows.extend(check_storage("owned-postgres16", kind, storage) for kind in ("group", "channel"))
        sdk = check_sdk(args.binary.resolve(), evidence) if args.binary else []
        (evidence / "verification.json").write_text(json.dumps(dict(
            passed=True, real_tcp=True, storage=rows, sdk_cases=sdk,
            explicit_owned_fixtures=True, native_ui_accepted=False, stages_complete=False,
        ), indent=2) + "\n", encoding="utf-8")
        print("[ok] real join requests: manager privacy, typed decisions, rollback/reload; SDK cases", len(sdk))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
