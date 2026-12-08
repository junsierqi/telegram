"""Verify real conversation call authority, durable control and encrypted UDP."""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users, sign_in
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import MessageType
from server.server.relay_peer import RelayPeerSession


def request(peer: Peer, kind: MessageType, payload: dict, expected: str) -> dict:
    response = peer.request(kind, payload)
    assert response["type"] == expected, (expected, response.get("type"), response.get("payload", {}).get("code"))
    return response["payload"]


def control(peer: Peer, conversation: str, operation: str = "get", *, call: str = "",
            revision: int = 0, key: str = "", error: str = "") -> dict:
    payload = {"conversation_id": conversation, "operation": operation, "conference_id": call,
               "revision": revision, "send_key": key}
    result = request(peer, MessageType.CONVERSATION_CALL_REQUEST, payload,
                     "error" if error else "conversation_call_state")
    if error:
        assert result["code"] == error, result
    return result


def group(peer: Peer, members: list[str], title: str, kind: str = "group") -> str:
    return request(peer, MessageType.CONVERSATION_CREATE, {
        "participant_user_ids": members, "title": title, "peer_kind": kind,
    }, "conversation_updated")["conversation_id"]


def events(peers: list[Peer], recipients: set[str]) -> None:
    for peer in peers:
        request(peer, MessageType.CONTACT_LIST_REQUEST, {}, "contact_list_response")
        hints = [event for event in peer.pending if event["type"] == "conversation_calls_changed"]
        assert bool(hints) == (peer.actor in recipients), (peer.actor, recipients, hints)
        for event in hints:
            assert event["actor_user_id"] == peer.actor
            assert event["session_id"] == peer.credential
            assert event["correlation_id"].startswith("push_")
            assert event["payload"] == {"user_id": peer.actor}, "Private call hint leaked group/participant data"
        peer.pending.clear()


def call_snapshot(app: ServerApplication) -> tuple:
    return deepcopy((app.state.conferences, app.state.conference_rooms, app.state.conference_media_routes))


def verify(storage: dict) -> None:
    relay_thread, relay = serve_udp_in_thread("127.0.0.1", 0)
    host, port = relay.server_address
    membership_time = [1000.0]
    parameters = dict(storage, clock=lambda: 1_800_000_000,
                      call_membership_clock=lambda: membership_time[0], call_relay_endpoint=f"{host}:{port}")
    try:
        app = ServerApplication(**parameters)
        ids = seed_users(app)
        ids["outside"] = app.auth_service.register(
            username="outside", password="outside_pw", display_name="Outside",
            device_id="bound-call-outside-seed",
        )["user_id"]
        relay.call_grant = _build_call_media_grant(app.state, membership_clock=lambda: membership_time[0])
        with ExitStack() as cleanup:
            address = cleanup.enter_context(local_server(app))
            peers = []
            for index, name in enumerate(("alice", "alice", "bob", "bob", "carol", "outside")):
                peer = cleanup.enter_context(Peer(address))
                sign_in(peer, name, "conversation-calls-" + str(index))
                peers.append(peer)
            alice, observer, bob, second, carol, outside = peers
            members = {alice.actor, bob.actor, carol.actor}
            conversation = group(alice, [bob.actor, carol.actor], "Actual bound call")
            events(peers, set())
            empty = control(alice, conversation)
            assert empty["can_start"] and empty["can_manage"] and empty["call"] is None
            assert not control(bob, conversation)["can_start"]
            control(outside, conversation, error="conversation_access_denied")
            control(alice, "conv_alice_bob", error="invalid_conversation_kind")
            for payload in (
                {"conversation_id": conversation, "operation": "start", "send_key": "wrong"},
                {"conversation_id": conversation, "operation": "get", "revision": True},
                {"conversation_id": conversation, "operation": "bad"},
                {"conversation_id": [], "operation": "get"},
            ):
                request(alice, MessageType.CONVERSATION_CALL_REQUEST, payload, "error")
            control(bob, conversation, "start", key="b" * 32, error="conversation_permission_denied")
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned call create failure")):
                control(alice, conversation, "start", key="a" * 32, error="unknown")
            assert not app.state.conferences and not app.state.conference_rooms
            events(peers, set())
            started = control(alice, conversation, "start", key="a" * 32)
            call = started["call"]
            identifier = call["conference_id"]
            assert call["conversation_id"] == conversation and call["member_here"]
            assert not call["link_available"] and "link_token" not in call
            assert not started["can_start"] and started["can_manage"]
            assert app.state.conferences[identifier].start_key_hash == hashlib.sha256(b"a" * 32).hexdigest()
            assert "a" * 32 not in json.dumps(app.state._runtime_payload())
            events(peers, members)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Replay must not write")) as saves:
                assert control(alice, conversation, "start", key="a" * 32)["call"]["conference_id"] == identifier
                saves.assert_not_called()
            control(alice, conversation, "start", key="c" * 32, error="conversation_call_already_active")
            control(observer, conversation, "join", call=identifier, error="call_participant_denied")
            control(outside, conversation, "join", call=identifier, error="conversation_access_denied")
            events(peers, set())
            request(alice, MessageType.BLOCK_USER_REQUEST, {"target_user_id": bob.actor}, "block_user_ack")
            denied = request(alice, MessageType.CONFERENCE_CREATE_REQUEST, {
                "title": "Still a private call", "invited_user_ids": [bob.actor],
            }, "error")
            assert denied["code"] == "blocked_by_recipient"
            joined = control(bob, conversation, "join", call=identifier)
            assert joined["call"]["member_here"] and not joined["can_manage"]
            events(peers, members)
            control(second, conversation, "join", call=identifier, error="call_participant_denied")
            control(bob, conversation, "end", call=identifier, revision=1, error="conversation_permission_denied")
            request(bob, MessageType.CONFERENCE_END_REQUEST,
                    {"conference_id": identifier, "revision": 1}, "error")
            events(peers, set())
            exported = request(alice, MessageType.ACCOUNT_EXPORT_REQUEST, {}, "account_export_response")
            assert len(exported["conferences"]) == 1
            assert not {"start_key_hash", "link_hash"}.intersection(exported["conferences"][0])
            request(alice, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
                "conversation_id": conversation, "target_user_id": bob.actor, "role": "admin",
            }, "conversation_updated")
            events(peers, {bob.actor})
            request(alice, MessageType.GROUP_PROFILE_UPDATE_REQUEST, {
                "conversation_id": conversation, "title": "Renamed actual call group", "description": "",
                "version": app.state.conversations[conversation].change_seq,
            }, "conversation_updated")
            events(peers, members)
            assert control(bob, conversation)["call"]["title"] == "Renamed actual call group"
            assert app.state.conferences[identifier].title == "Actual bound call"
            before = call_snapshot(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned call end failure")):
                control(bob, conversation, "end", call=identifier, revision=1, error="unknown")
            assert call_snapshot(app) == before
            events(peers, set())
            ended = control(bob, conversation, "end", call=identifier, revision=1)
            assert ended["call"]["ended"] and ended["call"]["participants"] == []
            events(peers, members)
            replay = control(alice, conversation, "start", key="a" * 32)
            assert replay["call"]["conference_id"] == identifier and replay["call"]["ended"]
            assert replay["can_start"]
            fresh = control(alice, conversation, "start", key="d" * 32)["call"]
            fresh_id = fresh["conference_id"]
            assert fresh_id != identifier
            events(peers, members)
            replay = control(alice, conversation, "start", key="a" * 32)
            assert replay["call"]["conference_id"] == identifier and not replay["can_start"]
            assert control(bob, conversation, "end", call=identifier, revision=1)["call"]["ended"]
            assert control(alice, conversation)["call"]["conference_id"] == fresh_id
            control(alice, conversation, "join", call=identifier, error="call_already_terminal")
            events(peers, set())
            control(bob, conversation, "join", call=fresh_id)
            events(peers, members)
            routes = []
            for peer in (alice, bob):
                result = request(peer, MessageType.CONFERENCE_RENDEZVOUS_REQUEST,
                                 {"conference_id": fresh_id}, "conference_rendezvous_info")
                assert len(result["peers"]) == 1
                routes.append(result["peers"][0])
            media = []
            for route in routes:
                session = RelayPeerSession(host, port, route["relay_sender_id"], route["relay_recipient_id"],
                    relay_key_b64=route["relay_key_b64"], relay_registration=route["relay_registration"])
                cleanup.callback(session.close)
                media.append(session)
            media[0].send(b"Actual authorized group audio")
            assert media[1].wait_for(1) == [b"Actual authorized group audio"]
            before = call_snapshot(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned member removal failure")):
                request(alice, MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
                    "conversation_id": conversation, "user_id": bob.actor,
                }, "error")
            assert call_snapshot(app) == before and bob.actor in app.state.conversations[conversation].participant_user_ids
            events(peers, set())
            media[0].send(b"Still authorized after rollback")
            assert media[1].wait_for(1) == [b"Still authorized after rollback"]
            request(alice, MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
                "conversation_id": conversation, "user_id": bob.actor,
            }, "conversation_updated")
            events(peers, members)
            assert relay.call_grant(routes[0]["relay_sender_id"]) is None
            assert relay.call_grant(routes[1]["relay_sender_id"]) is None
            media[0].send(b"Must not reach the removed member")
            try:
                media[1].wait_for(1, timeout=0.2)
            except TimeoutError:
                pass
            else:
                raise AssertionError("An old encrypted media route survived member removal")
            control(bob, conversation, error="conversation_access_denied")
            control(bob, conversation, "join", call=fresh_id, error="conversation_access_denied")
            request(bob, MessageType.CONFERENCE_JOIN_REQUEST, {
                "conference_id": fresh_id, "link_token": "x" * 43,
            }, "error")
            assert not request(bob, MessageType.CONVERSATION_CALLS_REQUEST, {}, "conversation_calls_response")["calls"]
            membership_time[0] += 46
            app.expire_ringing_calls()
            events(peers, {alice.actor, carol.actor})
            assert control(observer, conversation)["call"]["participants"] == []
            # Channel removal must terminate its binding in the same durable commit.
            channel = group(alice, [], "Bound call channel", "channel")
            channel_call = control(alice, channel, "start", key="e" * 32)["call"]
            events(peers, {alice.actor})
            before = call_snapshot(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned channel delete failure")):
                request(alice, MessageType.CHANNEL_DELETE_REQUEST,
                        {"conversation_id": channel, "confirmed": True}, "error")
            assert call_snapshot(app) == before and channel in app.state.conversations
            events(peers, set())
            request(alice, MessageType.CHANNEL_DELETE_REQUEST,
                    {"conversation_id": channel, "confirmed": True}, "conversation_history_updated")
            assert app.state.conferences[channel_call["conference_id"]].ended
            events(peers, {alice.actor})
            request(alice, MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": bob.actor}, "block_user_ack")
            empty_group = group(bob, [alice.actor, carol.actor], "Last member call")
            empty_call = control(bob, empty_group, "start", key="f" * 32)["call"]
            events(peers, members)
            for removed in (alice.actor, carol.actor):
                request(bob, MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
                    "conversation_id": empty_group, "user_id": removed,
                }, "conversation_updated")
                events(peers, {removed})
            request(bob, MessageType.CONVERSATION_LEAVE_REQUEST,
                    {"conversation_id": empty_group, "confirmed": True}, "conversation_updated")
            assert app.state.conferences[empty_call["conference_id"]].ended
            assert empty_call["conference_id"] not in app.state.conference_rooms
            events(peers, {bob.actor})
            # A failed staged end cannot be captured by another whole-state writer.
            entered, release, snapshot_started, snapshot_finished = (threading.Event() for _ in range(4))
            original_save = app.state.save_runtime_state

            def failed_write() -> None:
                if not entered.is_set():
                    entered.set()
                    assert release.wait(5)
                    raise OSError("Owned paused bound-call end")
                original_save()

            def independent_snapshot() -> None:
                snapshot_started.set()
                app.state.save_runtime_state()
                snapshot_finished.set()

            with (ThreadPoolExecutor(max_workers=2) as executor,
                  patch.object(app.state, "save_runtime_state", side_effect=failed_write)):
                failed = executor.submit(control, alice, conversation, "end", call=fresh_id,
                                         revision=fresh["revision"], error="unknown")
                assert entered.wait(5)
                snapshot = executor.submit(independent_snapshot)
                assert snapshot_started.wait(5)
                try:
                    assert not snapshot_finished.wait(0.1), "Another snapshot captured a staged failed end"
                finally:
                    release.set()
                failed.result(timeout=5)
                snapshot.result(timeout=5)
            assert not app.state.conferences[fresh_id].ended
            events(peers, set())
        restored = ServerApplication(**parameters)
        assert not restored.state.conferences[fresh_id].ended
        assert restored.state.conferences[channel_call["conference_id"]].ended
        with local_server(restored) as address, Peer(address) as owner, Peer(address) as remaining:
            sign_in(owner, "alice", "conversation-call-reloaded-owner")
            sign_in(remaining, "carol", "conversation-call-reloaded-member")
            state = control(owner, conversation)
            assert state["call"]["conference_id"] == fresh_id and state["call"]["participants"] == []
            assert control(owner, conversation, "start", key="d" * 32)["call"]["member_here"]
            assert len(restored.state.conferences) == 4, "Reload/replay duplicated a call"
            request(owner, MessageType.ACCOUNT_DELETE_REQUEST,
                    {"password": "alice_pw", "two_fa_code": ""}, "account_delete_response")
            assert fresh_id not in restored.state.conferences
            assert not request(remaining, MessageType.CONVERSATION_CALLS_REQUEST,
                               {}, "conversation_calls_response")["calls"]
    finally:
        relay.shutdown()
        relay.server_close()
        relay_thread.join(timeout=2)


def verify_pagination(storage: dict) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        sign_in(alice, "alice", "call-pages-alice")
        sign_in(bob, "bob", "call-pages-bob")
        for index in range(51):
            owner, other = (alice, bob) if index % 2 == 0 else (bob, alice)
            conversation = group(owner, [other.actor, ids["carol"]], "Paged call " + str(index))
            control(owner, conversation, "start", key=f"{index + 1:032x}")
        first = request(alice, MessageType.CONVERSATION_CALLS_REQUEST, {}, "conversation_calls_response")
        assert len(first["calls"]) == 50 and first["next_before"]
        second = request(alice, MessageType.CONVERSATION_CALLS_REQUEST,
                         {"before": first["next_before"]}, "conversation_calls_response")
        assert len(second["calls"]) == 1 and not second["next_before"]
        assert len({row["conversation_id"] for row in first["calls"] + second["calls"]}) == 51
        request(bob, MessageType.CONVERSATION_CALLS_REQUEST, {"before": first["next_before"]}, "error")
        request(alice, MessageType.CONVERSATION_CALLS_REQUEST, {"before": "not-a-cursor"}, "error")


def verify_sdk_mode(root: Path, binary: Path, mode: str) -> None:
    app = ServerApplication(db_file=str(root / ("sdk-" + mode + ".sqlite")))
    ids = seed_users(app)
    with local_server(app) as address, Peer(address) as seed:
        sign_in(seed, "alice", "sdk-bound-call-seed")
        conversation = group(seed, [ids["bob"], ids["carol"]], "Actual static SDK call")
        request(seed, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
            "conversation_id": conversation, "target_user_id": ids["bob"], "role": "admin",
        }, "conversation_updated")
        original = app.dispatch
        mutated = []

        def dispatch(message: dict, **kwargs) -> dict:
            response = original(message, **kwargs)
            if mutated:
                return response
            kind = message["type"]
            if mode.startswith("bad-list-") and kind == MessageType.CONVERSATION_CALLS_REQUEST:
                rows = response.get("payload", {}).get("calls", [])
                assert rows
                if mode == "bad-list-manage":
                    rows[0]["can_manage"] = "true"
                elif mode == "bad-list-count":
                    rows[0]["participant_count"] = True
                elif mode == "bad-list-duplicate":
                    rows.append(deepcopy(rows[0]))
                else:
                    rows[0]["peer_kind"] = "user"
                mutated.append(mode)
            if kind == MessageType.CONVERSATION_CALL_REQUEST:
                operation = message["payload"].get("operation")
                call = response.get("payload", {}).get("call")
                if call and ((mode == "bad-get-binding" and operation == "get")
                             or (mode.startswith("bad-start-") and operation == "start")):
                    if mode == "bad-start-member":
                        call["member_here"] = False
                    else:
                        call["conversation_id"] = "conv_other"
                    mutated.append(mode)
            return response

        with patch.object(app, "dispatch", side_effect=dispatch):
            subprocess.run([str(binary.resolve()), address[0], str(address[1]), conversation, mode],
                           check=True, timeout=60)
        assert bool(mutated) == mode.startswith("bad-")
    print("[ok] actual static SDK " + mode, flush=True)


def verify_sdk(root: Path, binary: Path) -> None:
    modes = ("happy", "bad-list-manage", "bad-list-count", "bad-list-duplicate", "bad-list-kind",
             "bad-get-binding", "bad-start-binding", "bad-start-member")
    for mode in modes:
        verify_sdk_mode(root, binary, mode)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="conversation-calls-") as directory:
        root = Path(directory)
        for kind in ("json", "sqlite"):
            key = "state_file" if kind == "json" else "db_file"
            verify({key: str(root / ("state." + kind))})
            verify_pagination({key: str(root / ("pages." + kind))})
            print("[ok] actual " + kind + " TCP/UDP authority, rollback, idempotency, paging and reload", flush=True)
        if args.sdk_exe:
            verify_sdk(root, args.sdk_exe)
    print("Conversation call requested local checks passed; desktop consumer/source-scale/physical PostgreSQL remain separate")


if __name__ == "__main__":
    main()
