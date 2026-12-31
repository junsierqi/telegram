"""Check owned call reply activation without changing ordinary fixture defaults."""
from __future__ import annotations

import argparse
from collections.abc import Iterator
from contextlib import ExitStack, contextmanager
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.call_transport_fixture import drop_first_call_reply
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


@contextmanager
def controlled_server(
    app: ServerApplication, mode: str
) -> Iterator[tuple[tuple[str, int], list[str], threading.Event]]:
    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    active = threading.Event()
    if mode == "controlled":
        dropped = drop_first_call_reply(server, state="canceled", enabled=active.is_set)
    elif mode == "legacy-canceled":
        dropped = drop_first_call_reply(server, state="canceled")
    else:
        assert mode == "legacy-ringing"
        dropped = drop_first_call_reply(server)
    thread = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True)
    thread.start()
    try:
        yield server.server_address, dropped, active
    finally:
        server.shutdown()
        server.server_close()
        thread.join(5)
        assert not thread.is_alive(), "Owned activation server did not stop"


def close_peer(peer: Peer) -> None:
    if not peer.stream.closed:
        peer.close()


def connect_peer(address: tuple[str, int], cleanup: ExitStack) -> Peer:
    peer = Peer(address)
    cleanup.callback(close_peer, peer)
    return peer


def resume_peer(address: tuple[str, int], previous: Peer, cleanup: ExitStack) -> Peer:
    peer = connect_peer(address, cleanup)
    peer.credential, peer.actor = previous.credential, previous.actor
    close_peer(previous)
    return peer


def expect_dropped(peer: Peer, operation: MessageType, payload: dict) -> None:
    peer.socket.settimeout(0.5)
    try:
        peer.request(operation, payload)
    except TimeoutError:
        return
    raise AssertionError("The explicitly active first reply was not dropped")


def ring(peer: Peer, recipient: Peer, request_id: str) -> str:
    response = peer.request(MessageType.CALL_INVITE_REQUEST, {
        "callee_user_id": recipient.actor, "kind": "audio", "request_id": request_id,
    })
    assert response["type"] == "call_state" and response["payload"]["state"] == "ringing", response
    return response["payload"]["call_id"]


def cancel(peer: Peer, identifier: str) -> None:
    response = peer.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})
    assert response["type"] == "call_state" and response["payload"]["state"] == "canceled", response


def verify_case(directory: Path, storage: str, mode: str) -> dict:
    directory.mkdir()
    options = {"state_file" if storage == "json" else "db_file": str(directory / ("state." + storage))}
    app = ServerApplication(**options)
    identifiers: list[str] = []
    with controlled_server(app, mode) as (address, dropped, active), ExitStack() as cleanup:
        alice = connect_peer(address, cleanup)
        bob = connect_peer(address, cleanup)
        alice.login("alice")
        bob.login("bob")
        anonymous = connect_peer(address, cleanup)
        if mode == "legacy-ringing":
            expect_dropped(alice, MessageType.CALL_INVITE_REQUEST, {
                "callee_user_id": bob.actor, "kind": "audio", "request_id": "1" * 32,
            })
            assert len(app.state.calls) == 1
            identifier = next(iter(app.state.calls))
            assert dropped == [identifier]
            identifiers.append(identifier)
            alice = resume_peer(address, alice, cleanup)
            response = alice.request(MessageType.CALL_GET_REQUEST, {"call_id": identifier})
            assert response["type"] == "call_state" and response["payload"]["state"] == "ringing"
            cancel(alice, identifier)
        else:
            first = ring(alice, bob, "1" * 32)
            identifiers.append(first)
            denied = anonymous.request(MessageType.CALL_GET_REQUEST, {"call_id": first})
            assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session", denied
            if mode == "controlled":
                cancel(alice, first)
                assert not dropped, "An inactive gate consumed the first matching reply"
                active.set()
                identifier = ring(alice, bob, "2" * 32)
                identifiers.append(identifier)
            else:
                identifier = first
            expect_dropped(alice, MessageType.CALL_END_REQUEST, {"call_id": identifier})
            assert dropped == [identifier] and app.state.calls[identifier].state == "canceled"
            alice = resume_peer(address, alice, cleanup)
            response = alice.request(MessageType.CALL_GET_REQUEST, {"call_id": identifier})
            assert response["type"] == "call_state" and response["payload"]["state"] == "canceled"
        # The same helper instance cannot drop twice, including after reconnect.
        following = ring(alice, bob, "3" * 32)
        identifiers.append(following)
        cancel(alice, following)
        assert len(dropped) == 1
        if mode == "controlled":
            active.clear()
            final = ring(alice, bob, "4" * 32)
            identifiers.append(final)
            cancel(alice, final)
            assert len(dropped) == 1
        assert all(identifier in app.state.call_history for identifier in identifiers)
    restored = ServerApplication(**options)
    assert all(identifier in restored.state.call_history and restored.state.call_history[identifier].outcome == "canceled"
               for identifier in identifiers), "Transport faults did not preserve committed call state"
    with local_server(restored) as address, Peer(address) as reader:
        reader.credential, reader.actor = alice.credential, alice.actor
        response = reader.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})
        assert response["type"] == "call_history_response", response
        retained = {entry["call_id"]: entry for entry in response["payload"]["entries"]}
        assert all(identifier in retained and retained[identifier]["outcome"] == "canceled"
                   for identifier in identifiers), "Reloaded history API did not retain terminal outcomes"
    return {"storage": storage, "mode": mode, "passed": True,
            "calls_retained": len(identifiers), "replies_dropped": 1,
            "boundary": "Owned real TCP/production factory and durable Store reopen; response activation is fixture-only, not a main CLI process replacement or native media acceptance."}


def verify(directory: Path) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    helper = ROOT / "scripts/call_transport_fixture.py"
    source_hash = hashlib.sha256(helper.read_bytes()).hexdigest()
    rows = []
    for storage in ("json", "sqlite"):
        for mode in ("controlled", "legacy-canceled", "legacy-ringing"):
            rows.append(verify_case(directory / (storage + "-" + mode), storage, mode))
            print("[ok ] owned call reply activation", storage, mode, flush=True)
    assert source_hash == hashlib.sha256(helper.read_bytes()).hexdigest()
    (directory / "verification.json").write_text(json.dumps({
        "passed": True, "validation_type": "fixture-only", "rows": rows,
        "helper_sha256": source_hash,
        "boundary": "Six transport activation controls with actual TCP, account validation and durable factory reload. Separate normal native UI/service and foreign-platform acceptance required."}, indent=2) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.evidence_dir:
        verify(args.evidence_dir.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="owned-call-fixture-activation-") as directory:
            verify(Path(directory))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
