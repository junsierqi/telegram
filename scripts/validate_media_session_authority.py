"""Verify configured session authority on owned CLI remote/call/conference media."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
from threading import Event, Thread
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from scripts.validate_connection_resume import local_server
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.media_plane import ACK_PREFIX, ACK_SEP, send_probe
from server.server.protocol import MessageType
from server.server.relay_peer import RelayPeerSession


@contextmanager
def owned_service(folder: Path, storage: str, ttl_seconds: int):
    with socket.socket() as selection:
        selection.bind(("127.0.0.1", 0))
        tcp_port = selection.getsockname()[1]
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as selection:
        selection.bind(("127.0.0.1", 0))
        udp_port = selection.getsockname()[1]
    storage_options = (["--db-file", str(folder / "service.sqlite")] if storage == "sqlite"
                       else ["--state-file", str(folder / "state.json")])
    command = [sys.executable, "-u", "-m", "server.main", "--tcp-server", "--host", "127.0.0.1",
        "--port", str(tcp_port), "--udp-port", str(udp_port),
        "--session-ttl-seconds", str(ttl_seconds), "--attachment-dir", str(folder / "blobs"),
        *storage_options]
    environment = {key: value for key, value in os.environ.items()
                   if not key.startswith("TELEGRAM_")}
    environment["PYTHONUTF8"] = "1"
    with (folder / "service.log").open("x", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=ROOT, env=environment,
            stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 30
            while True:
                assert process.poll() is None, "Owned service exited before readiness"
                try:
                    with socket.create_connection(("127.0.0.1", tcp_port), timeout=0.25):
                        break
                except OSError:
                    assert time.monotonic() < deadline, "Owned service readiness timed out"
                    time.sleep(0.05)
            yield ("127.0.0.1", tcp_port), udp_port, process.pid
        finally:
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=10)


def heartbeat(peer: Peer) -> None:
    response = peer.request(MessageType.HEARTBEAT_PING, {})
    assert response["type"] == "heartbeat_ack", "Live participant lost its authoritative session"


def media_routes(alice: Peer, bob: Peer, kind: str) -> list[dict]:
    if kind == "remote":
        invitation = alice.request(MessageType.REMOTE_INVITE, {
            "requester_device_id": "connection-fixture-alice",
            "target_device_id": "connection-fixture-bob",
        })
        assert invitation["type"] == "remote_session_state"
        approved = bob.request(MessageType.REMOTE_APPROVE,
            {"remote_session_id": invitation["payload"]["remote_session_id"]})
        assert approved["type"] == "remote_relay_assignment"
        return []
    if kind == "call":
        invitation = alice.request(MessageType.CALL_INVITE_REQUEST,
            {"callee_user_id": bob.actor, "callee_device_id": "connection-fixture-bob"})
        assert invitation["type"] == "call_state"
        target = {"call_id": invitation["payload"]["call_id"]}
        accepted = bob.request(MessageType.CALL_ACCEPT_REQUEST, target)
        assert accepted["type"] == "call_state" and accepted["payload"]["state"] == "accepted"
        routes = [peer.request(MessageType.CALL_RENDEZVOUS_REQUEST, target)
                  for peer in (alice, bob)]
        assert all(route["type"] == "call_rendezvous_info" for route in routes)
        return [route["payload"] for route in routes]
    room = alice.request(MessageType.CONFERENCE_CREATE_REQUEST,
        {"title": "Owned session authority", "invited_user_ids": [bob.actor]})
    assert room["type"] == "conference_state"
    target = {"conference_id": room["payload"]["conference_id"]}
    assert bob.request(MessageType.CONFERENCE_JOIN_REQUEST, target)["type"] == "conference_state"
    routes = [peer.request(MessageType.CONFERENCE_RENDEZVOUS_REQUEST, target)
              for peer in (alice, bob)]
    assert all(route["type"] == "conference_rendezvous_info" for route in routes)
    assert all(len(route["payload"]["peers"]) == 1 for route in routes)
    return [route["payload"]["peers"][0] for route in routes]


def remote_probe(port: int, credential: str, *, allowed: bool) -> None:
    payload = b"owned-session-authority"
    try:
        response = send_probe("127.0.0.1", port, credential, payload,
            timeout=1.0 if allowed else 0.4)
    except socket.timeout:
        assert not allowed, "Live approved remote participant lost its route"
    else:
        assert allowed, "Expired remote credential still passed before any TCP eviction"
        assert response == ACK_PREFIX + credential.encode() + ACK_SEP + payload


def relay_probe(peers: list[RelayPeerSession], payload: bytes, *, allowed: bool) -> None:
    peers[0].send(payload)
    try:
        received = peers[1].wait_for(1, timeout=1 if allowed else 0.4)
    except TimeoutError:
        assert not allowed, "Live negotiated media did not arrive"
    else:
        assert allowed, "Expired counterpart still received media before any TCP eviction"
        assert received == [payload]


def verify(folder: Path, storage: str, kind: str, ttl_seconds: int) -> dict:
    folder.mkdir()
    media = []
    with owned_service(folder, storage, ttl_seconds) as (address, udp_port, process_id):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            routes = media_routes(alice, bob, kind)
            try:
                for route in routes:
                    media.append(RelayPeerSession("127.0.0.1", udp_port,
                        route["relay_sender_id"], route["relay_recipient_id"],
                        relay_key_b64=route["relay_key_b64"],
                        relay_registration=route["relay_registration"]))
                if kind == "remote":
                    remote_probe(udp_port, bob.credential, allowed=True)
                else:
                    relay_probe(media, b"owned media before expiry", allowed=True)
                heartbeat(alice)
                heartbeat(bob)
                time.sleep(3.0)
                heartbeat(alice)
                time.sleep(2.3)
                # Alice remains active. Bob alone has crossed the configured
                # five-second TTL. A rejected UDP packet must not renew it.
                if kind == "remote":
                    remote_probe(udp_port, bob.credential, allowed=ttl_seconds == 0)
                    remote_probe(udp_port, alice.credential, allowed=True)
                else:
                    relay_probe(media, b"owned media after idle interval", allowed=ttl_seconds == 0)
                heartbeat(alice)
                response = bob.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": ["u_bob"]})
                if ttl_seconds:
                    assert response["type"] == "error" and response["payload"]["code"] == "invalid_session"
                else:
                    assert response["type"] == "presence_query_response"
            finally:
                for peer in media:
                    peer.close()
    return {"storage": storage, "kind": kind, "ttl_seconds": ttl_seconds,
        "owned_service_pid": process_id, "live_positive": True,
        "only_counterpart_idle": True, "media_checked_before_expired_tcp_request": True,
        "expected_expiry_denial": bool(ttl_seconds), "ttl_zero_compatibility": ttl_seconds == 0}


def verify_permission_rollback() -> dict:
    app = ServerApplication(call_relay_endpoint="127.0.0.1:1")
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        routes = media_routes(alice, bob, "call")
        grant = _build_call_media_grant(app.state,
            session_resolver=app.auth_service.resolve_session, state_access=app._access_state)
        sender = routes[0]["relay_sender_id"]
        assert grant(sender) is not None
        started, finished = Event(), Event()
        results, errors = [], []

        def read_grant() -> None:
            started.set()
            try:
                results.append(grant(sender))
            except Exception as error:
                errors.append(type(error).__name__)
            finally:
                finished.set()

        reader = Thread(target=read_grant)
        try:
            with app._access_state(exclusive=True):
                session = app.state.sessions.pop(bob.credential)
                try:
                    reader.start()
                    assert started.wait(2)
                    assert not finished.wait(0.15), "Media observed a staged permission change"
                    locked = app.state.calls_lock.acquire(timeout=2)
                    assert locked, "Media acquired the domain lock before the permission guard"
                    app.state.calls_lock.release()
                finally:
                    app.state.sessions[bob.credential] = session
        finally:
            if reader.ident is not None:
                reader.join(timeout=3)
        assert not reader.is_alive() and not errors
        assert finished.is_set() and len(results) == 1 and results[0] is not None
    return {"validation_type": "fixture-only", "owned_staged_permission_rollback": True,
        "reader_waited_for_permission_commit_or_rollback": True,
        "permission_guard_precedes_domain_lock": True, "active_grant_restored": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    assert not (evidence / "verification.json").exists(), "Use fresh owned evidence"
    rollback = verify_permission_rollback()
    rows = []
    for storage in ("json", "sqlite"):
        for kind in ("remote", "call", "conference"):
            for ttl_seconds in (5, 0):
                name = storage + "-" + kind + "-ttl" + str(ttl_seconds)
                rows.append(verify(evidence / name, storage, kind, ttl_seconds))
                (evidence / "progress.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
                print("[ok] configured media authority", name, flush=True)
    (evidence / "verification.json").write_text(json.dumps({
        "passed": True, "validation_type": "real-product-path", "rows": rows,
        "permission_rollback_control": rollback,
        "source_sha256": hashlib.sha256((ROOT / "server/main.py").read_bytes()).hexdigest(),
        "boundary": "Owned real production CLI TCP/UDP, JSON/SQLite, remote approval, accepted call and conference routes through existing relay peer APIs. One participant remains active while its counterpart expires; media denial precedes expired TCP access. TTL0 and pre-expiry positives retained. No physical desktop/device, hosted service, cryptographic primitive changes, restart or whole-stage acceptance."}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
