"""Check invitation admission visibility and durable rollback through real TCP.

Controlled save faults and barriers exercise actual app access and persistence
guards. No invitation credential or successful membership result is mocked.
"""
from __future__ import annotations

import copy
import json
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from dataclasses import asdict
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CASES = ("create", "revoke", "request", "join", "approve", "deny", "public-join", "add")
ADMISSIONS = {"request", "join", "approve", "deny", "public-join", "add"}


def check_transaction(storage: dict[str, str], operation: str) -> None:
    app = ServerApplication(**storage)
    staged = threading.Event()
    release = threading.Event()
    snapshot_started = threading.Event()
    snapshot_finished = threading.Event()
    read_entered = threading.Event()
    read_finished = threading.Event()
    original_save = app.state.save_runtime_state
    original_dispatch = app.dispatch

    def failed_save() -> None:
        if threading.current_thread().name.startswith("invite-snapshot"):
            original_save()
            return
        staged.set()
        assert release.wait(5), "Owned failed transaction was not released"
        raise OSError("Owned invitation persistence failure")

    def observed_dispatch(message: dict, **kwargs) -> dict:
        if message.get("type") == MessageType.MESSAGE_SEARCH_REQUEST.value:
            read_entered.set()
        return original_dispatch(message, **kwargs)

    def snapshot() -> None:
        snapshot_started.set()
        try:
            with app.state.persistence_guard():
                app.state.users["u_alice"].bio = "Independent committed snapshot"
                app.state.save_runtime_state()
        finally:
            snapshot_finished.set()

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as guest, Peer(endpoint) as reader:
        owner.login("alice")
        guest.login("bob")
        reader.login("bob")
        created = owner.request(MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Owned invitation transaction",
            "channel_username": "owned_invite_channel" if operation == "public-join" else ""})
        assert created["type"] == "conversation_updated"
        identifier = created["payload"]["conversation_id"]
        target = {"conversation_id": identifier}
        assert owner.request(MessageType.MESSAGE_SEND, {
            **target, "text": "Owned confidential transaction history"})["type"] == "message_deliver"
        tokens = []
        invitation = {}
        if operation in {"revoke", "request", "join", "approve", "deny"}:
            response = owner.request(MessageType.INVITE_LINK_CREATE_REQUEST, {
                **target, "approval_required": operation in {"request", "approve", "deny"}})
            assert response["type"] == "invite_link_create_response"
            invitation = response["payload"]
            tokens.append(invitation["token"])
        if operation in {"approve", "deny"}:
            pending = guest.request(MessageType.INVITE_LINK_REDEEM_REQUEST, {"token": invitation["token"]})
            assert pending["type"] == "invite_link_redeem_response"
            assert pending["payload"]["status"] == "pending"
        requests = {
            "create": (owner, MessageType.INVITE_LINK_CREATE_REQUEST, target),
            "revoke": (owner, MessageType.INVITE_LINK_REVOKE_REQUEST,
                       {**target, "invite_id": invitation.get("invite_id", "")}),
            "request": (guest, MessageType.INVITE_LINK_REDEEM_REQUEST,
                        {"token": invitation.get("token", "")}),
            "join": (guest, MessageType.INVITE_LINK_REDEEM_REQUEST,
                     {"token": invitation.get("token", "")}),
            "approve": (owner, MessageType.JOIN_REQUEST_RESOLVE_REQUEST,
                        {**target, "user_id": "u_bob", "approved": True}),
            "deny": (owner, MessageType.JOIN_REQUEST_RESOLVE_REQUEST,
                     {**target, "user_id": "u_bob", "approved": False}),
            "public-join": (guest, MessageType.CHANNEL_JOIN_REQUEST,
                            {"username": "owned_invite_channel"}),
            "add": (owner, MessageType.CONVERSATION_ADD_PARTICIPANT,
                    {**target, "user_id": "u_bob"}),
        }
        peer, kind, payload = requests[operation]
        search = {"conversation_id": identifier, "query": "confidential"}
        assert not reader.request(MessageType.MESSAGE_SEARCH_REQUEST, search)["payload"]["results"]
        before = asdict(app.state.conversations[identifier])
        preferences = copy.deepcopy((app.state.archived_conversations, app.state.conversation_mutes,
                                     app.state.conversation_preference_versions))

        def read() -> dict:
            try:
                return reader.request(MessageType.MESSAGE_SEARCH_REQUEST, search)
            finally:
                read_finished.set()

        with (
            ThreadPoolExecutor(max_workers=1, thread_name_prefix="invite-request") as requester,
            ThreadPoolExecutor(max_workers=1, thread_name_prefix="invite-snapshot") as observer,
            ThreadPoolExecutor(max_workers=1, thread_name_prefix="invite-reader") as querier,
            patch.object(app.state, "save_runtime_state", side_effect=failed_save),
            patch.object(app, "dispatch", side_effect=observed_dispatch),
        ):
            failing = requester.submit(peer.request, kind, payload)
            persisted = queried = None
            try:
                assert staged.wait(5), "Actual invitation did not reach its save"
                persisted = observer.submit(snapshot)
                queried = querier.submit(read)
                assert snapshot_started.wait(5) and read_entered.wait(5)
                snapshot_completed_early = snapshot_finished.wait(.15)
                query_completed_early = read_finished.wait(.15)
            finally:
                release.set()
                failed = failing.result(timeout=8)
                if persisted is not None:
                    persisted.result(timeout=8)
                if queried is not None:
                    answer = queried.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
            assert not snapshot_completed_early, "Concurrent snapshot published an uncommitted invitation"
            if operation in ADMISSIONS:
                assert not query_completed_early, "API reader bypassed pending admission isolation"
            assert answer["type"] == "message_search_response" and not answer["payload"]["results"], (
                "Failed provisional membership exposed confidential history")

        assert asdict(app.state.conversations[identifier]) == before
        assert (app.state.archived_conversations, app.state.conversation_mutes,
                app.state.conversation_preference_versions) == preferences
        restored = ServerApplication(**storage)
        assert asdict(restored.state.conversations[identifier]) == before, (
            "A concurrent successful snapshot persisted failed admission state")
        assert restored.state.users["u_alice"].bio == "Independent committed snapshot"
        for token in tokens:
            assert token not in json.dumps(restored.state._runtime_payload())

        retried = peer.request(kind, payload)
        assert retried["type"] != "error", "Successful retry failed after rollback"
        if operation == "create":
            tokens.append(retried["payload"]["token"])
            assert len(app.state.conversations[identifier].invite_links) == 1
        elif operation == "revoke":
            denied = guest.request(MessageType.INVITE_LINK_REDEEM_REQUEST, {"token": invitation["token"]})
            assert denied["type"] == "error" and denied["payload"]["code"] == "invite_invalid_or_expired"
        elif operation == "request":
            assert retried["payload"]["status"] == "pending"
            assert "u_bob" in app.state.conversations[identifier].join_requests
        elif operation == "deny":
            assert "u_bob" not in app.state.conversations[identifier].join_requests
        else:
            assert app.state.conversations[identifier].participant_user_ids.count("u_bob") == 1
            allowed = reader.request(MessageType.MESSAGE_SEARCH_REQUEST, search)
            assert allowed["type"] == "message_search_response" and len(allowed["payload"]["results"]) == 1
        restored = ServerApplication(**storage)
        assert asdict(restored.state.conversations[identifier]) == asdict(app.state.conversations[identifier])
        for token in tokens:
            assert token not in json.dumps(restored.state._runtime_payload())


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="invitation-transactions-") as directory:
        for name, field, extension in (("JSON", "state_file", "json"), ("SQLite", "db_file", "sqlite")):
            for operation in CASES:
                check_transaction({field: str(Path(directory) / (operation + "." + extension))}, operation)
                print(f"[ok] {name} {operation}: isolated read/snapshot, rollback, retry, digest and restart", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
