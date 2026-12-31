"""Check real cache HTTP I/O and owned TCP authority/durability; no hosted Redis."""
from __future__ import annotations

import argparse
import base64
import hashlib
import io
import json
import logging
import sys
import threading
import time
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.redis_cache import RedisCacheBridge, RedisHttpTransport


class OwnedGateway:
    """HTTP protocol fixture with independent byte storage and a manual TTL clock."""

    def __init__(self) -> None:
        self.now = 1000.0
        self.mode = "normal"
        self.token = "owned-cache-http-only"
        self.entries: dict[str, tuple[float, bytes]] = {}
        self.operations: list[dict] = []
        self.lock = threading.Lock()
        self.redirect_hits = 0

    def store(self, key: str, value: bytes, ttl: int = 60) -> None:
        with self.lock:
            self.entries[key] = (self.now + ttl, value)

    def handler(self):
        gateway = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format, *arguments):
                pass

            def reply(self, status: int, value: object, *, raw: bytes | None = None) -> None:
                body = json.dumps(value).encode() if raw is None else raw
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                try:
                    self.wfile.write(body)
                except ConnectionError:
                    pass

            def do_GET(self):
                self.execute()

            def do_POST(self):
                self.execute()

            def execute(self) -> None:
                if self.path == "/redirect-target":
                    gateway.redirect_hits += 1
                    self.reply(200, {"result": None})
                    return
                if self.headers.get("Authorization") != "Bearer " + gateway.token:
                    self.reply(401, {"error": "owned authorization failure"})
                    return
                if gateway.mode == "redirect":
                    self.send_response(302)
                    self.send_header("Location", "/redirect-target")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                if gateway.mode == "stall":
                    time.sleep(0.2)
                controls = {
                    "http-error": (503, {"error": "owned unavailable"}),
                    "remote-error": (200, {"error": gateway.token}),
                    "bad-json": (200, None),
                    "bad-shape": (200, []),
                    "missing-result": (200, {}),
                    "bad-base64": (200, {"result": "!not-base64!"}),
                    "oversize": (200, None),
                }
                if gateway.mode in controls:
                    status, value = controls[gateway.mode]
                    raw = (b"not-json" if gateway.mode == "bad-json" else
                           b"x" * 1_048_577 if gateway.mode == "oversize" else None)
                    self.reply(status, value, raw=raw)
                    return
                parts = [unquote(part) for part in urlsplit(self.path).path.strip("/").split("/")]
                if parts[0] == "cache":
                    parts = parts[1:]
                command, key = parts[:2]
                assert self.headers.get("Upstash-Encoding") == "base64"
                length = int(self.headers.get("Content-Length", "0"))
                assert 0 <= length <= 100_000
                data = self.rfile.read(length)
                with gateway.lock:
                    gateway.operations.append({"command": command,
                        "key_sha256": hashlib.sha256(key.encode()).hexdigest(),
                        "body_bytes": len(data), "method": self.command})
                    entry = gateway.entries.get(key)
                    if entry is not None and entry[0] <= gateway.now:
                        del gateway.entries[key]
                        entry = None
                    if command == "SETEX":
                        assert self.command == "POST" and len(parts) == 3
                        gateway.entries[key] = (gateway.now + int(parts[2]), data)
                        result = "OK"
                    elif command == "GET":
                        result = base64.b64encode(entry[1]).decode() if entry is not None else None
                    elif command == "DEL":
                        result = int(gateway.entries.pop(key, None) is not None)
                    else:
                        raise AssertionError("Unexpected owned cache command")
                self.reply(200, {"result": result})

        return Handler


@contextmanager
def owned_gateway():
    gateway = OwnedGateway()
    server = ThreadingHTTPServer(("127.0.0.1", 0), gateway.handler())
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield gateway, "http://127.0.0.1:" + str(server.server_port)
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)
        assert not thread.is_alive()


def expect_error(action, error_type=RuntimeError) -> None:
    try:
        action()
    except error_type as error:
        assert "owned-cache-http-only" not in str(error)
    else:
        raise AssertionError("Expected owned cache error was not raised")


def verify_wire(gateway: OwnedGateway, endpoint: str) -> list[str]:
    stream = io.StringIO()
    logger = logging.Logger("owned-cache-validation", level=logging.INFO)
    logger.addHandler(logging.StreamHandler(stream))
    transport = RedisHttpTransport(endpoint_url=endpoint + "/cache", token=gateway.token,
                                   dry_run=False, logger=logger)
    key = "owned-sensitive-key:/ %\u4e2d"
    value = bytes(range(256)) * 256
    transport.setex(key, 30, value)
    assert transport.get(key) == value
    transport.delete(key)
    assert transport.get(key) is None
    transport.setex(key, 2, b"")
    assert transport.get(key) == b""
    gateway.now += 3
    assert transport.get(key) is None
    assert key not in stream.getvalue() and gateway.token not in stream.getvalue()
    dry = RedisHttpTransport(endpoint_url=endpoint, token=gateway.token)
    before = len(gateway.operations)
    dry.setex(key, 30, value)
    assert dry.get(key) is None
    dry.delete(key)
    assert len(gateway.operations) == before and len(dry.calls) == 3
    expect_error(lambda: RedisHttpTransport(dry_run=False).get(key), PermissionError)
    for ttl in (0, -1, True, 1.5):
        expect_error(lambda: transport.setex(key, ttl, b"x"), ValueError)
    for timeout in (0, -1, float("nan"), float("inf")):
        expect_error(lambda: RedisHttpTransport(timeout_seconds=timeout), ValueError)
    for mode in ("http-error", "remote-error", "bad-json", "bad-shape", "missing-result",
                 "bad-base64", "oversize", "redirect", "stall"):
        gateway.mode = mode
        selected = (RedisHttpTransport(endpoint_url=endpoint, token=gateway.token, dry_run=False,
                                       timeout_seconds=0.05) if mode == "stall" else transport)
        expect_error(lambda: selected.get(key))
    gateway.mode = "normal"
    assert gateway.redirect_hits == 0
    expect_error(lambda: RedisHttpTransport(endpoint_url=endpoint, token="owned-invalid",
                                           dry_run=False).get(key))
    assert transport.get(key) is None

    def worker(index: int) -> None:
        own_key = "owned-concurrent-" + str(index)
        own_value = str(index).encode()
        transport.setex(own_key, 30, own_value)
        assert transport.get(own_key) == own_value
        transport.delete(own_key)

    failures = []

    def checked_worker(index: int) -> None:
        try:
            worker(index)
        except Exception as error:
            failures.append(type(error).__name__)

    threads = [threading.Thread(target=checked_worker, args=(index,)) for index in range(4)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join(timeout=10)
        assert not thread.is_alive()
    assert not failures, failures
    return ["binary-unicode-key", "empty-bytes", "ttl-miss-delete", "dry-run-compatibility",
            "missing-credential-compatibility", "bounded-error-controls", "redirect-not-followed",
            "secret-free-logging", "concurrent-byte-isolation"]


def verify_schema(gateway: OwnedGateway, bridge: RedisCacheBridge) -> None:
    for value in ([], False, {}, {"user_id": "u_bob", "online": True, "last_seen_at_ms": 1},
                  {"user_id": "u_alice", "online": "false", "last_seen_at_ms": 1},
                  {"user_id": "u_alice", "online": True, "last_seen_at_ms": "bad"},
                  {"user_id": "u_alice", "online": True, "last_seen_at_ms": 2 ** 64}):
        gateway.store("tg:presence:u_alice", json.dumps(value).encode())
        assert bridge.get_presence("u_alice") is None
    for value in ([], False, {}, {"session_id": "another-owned-session"},
                  {"session_id": "owned-session", "user_id": "u_alice", "device_id": "owned",
                   "last_seen_at": float("inf")},
                  {"session_id": "owned-session", "user_id": "u_alice", "device_id": "owned",
                   "last_seen_at": 10 ** 400}):
        gateway.store("tg:session:owned-session", json.dumps(value).encode())
        assert bridge.get_session("owned-session") is None
    gateway.store("tg:presence:u_alice", b"\xff not-json")
    assert bridge.get_presence("u_alice") is None
    bridge.set_presence("u_alice", online=True, last_seen_at_ms=1234)
    assert bridge.get_presence("u_alice")["last_seen_at_ms"] == 1234
    bridge.set_session("owned-session", user_id="u_alice", device_id="owned", last_seen_at=12.5)
    assert bridge.get_session("owned-session")["last_seen_at"] == 12.5


def status(peer: Peer, user_id: str) -> dict:
    response = peer.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": [user_id]})
    assert response["type"] == "presence_query_response", response.get("type")
    return response["payload"]["users"][0]


def verify_service(gateway: OwnedGateway, endpoint: str, directory: Path, storage_kind: str) -> None:
    directory.mkdir()
    storage = {"db_file" if storage_kind == "sqlite" else "state_file":
               str(directory / ("service.sqlite" if storage_kind == "sqlite" else "state.json")),
               "attachment_dir": str(directory / "blobs")}
    transport = RedisHttpTransport(endpoint_url=endpoint, token=gateway.token, dry_run=False)
    bridge = RedisCacheBridge(transport)
    app = ServerApplication(**storage, redis_cache=bridge)
    app.rate_limiter.configure("presence_query_request", rate=10.0, burst=50)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as controller:
        alice.login("alice")
        bob.login("bob")
        logged = controller.request(MessageType.LOGIN_REQUEST,
            {"username": "alice", "password": "alice_pw", "device_id": "owned-cache-controller"})
        assert logged["type"] == "login_response"
        controller.credential = logged["payload"]["session_id"]
        controller.actor = logged["payload"]["user_id"]
        assert status(bob, "u_alice")["online"]
        assert bridge.get_session(alice.credential)["user_id"] == "u_alice"
        before = len(gateway.operations)
        assert status(bob, "u_alice")["online"]
        assert any(row["command"] == "GET" for row in gateway.operations[before:])
        saved = alice.request(MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST,
                              {"revision": 0, "audience": "nobody"})
        assert saved["type"] == "presence_privacy_response"
        assert not status(bob, "u_alice")["online"]
        assert status(alice, "u_alice")["online"]
        restored = alice.request(MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST,
                                 {"revision": 1, "audience": "everybody"})
        assert restored["payload"]["revision"] == 2
        denied = bob.request(MessageType.HEARTBEAT_PING, {}, actor="u_alice")
        assert denied["type"] == "error" and denied["payload"]["code"] == "session_actor_mismatch"
        for value in ([], False, {"user_id": "u_bob", "online": False, "last_seen_at_ms": 0},
                      {"user_id": "u_alice", "online": True, "last_seen_at_ms": "bad"}):
            gateway.store("tg:presence:u_alice", json.dumps(value).encode())
            assert status(bob, "u_alice")["online"]
        gateway.mode = "http-error"
        assert status(bob, "u_alice")["online"]
        gateway.mode = "normal"
        revoked_credential = alice.credential
        response = controller.request(MessageType.DEVICE_REVOKE_REQUEST,
                                      {"device_id": "connection-fixture-alice"})
        assert response["type"] == "device_list_response"
        assert bridge.get_session(revoked_credential) is None
        bridge.set_session(revoked_credential, user_id="u_alice", device_id="owned-forged-cache",
                           last_seen_at=time.time())
        with Peer(address) as stale:
            denied = stale.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": ["u_alice"]},
                                   credential=revoked_credential, actor="u_alice")
            assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session"
    reopened = ServerApplication(**storage, redis_cache=bridge)
    with local_server(reopened) as address, Peer(address) as peer:
        denied = peer.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": ["u_alice"]},
                              credential=revoked_credential, actor="u_alice")
        assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session"
        peer.login("alice")
        privacy = peer.request(MessageType.PRESENCE_PRIVACY_GET_REQUEST, {})
        assert privacy["payload"]["revision"] == 2 and privacy["payload"]["audience"] == "everybody"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, default=ROOT / "artifacts/redis-http-validation")
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    assert not (evidence / "verification.json").exists(), "Use fresh owned evidence"
    with owned_gateway() as (gateway, endpoint):
        checks = verify_wire(gateway, endpoint)
        bridge = RedisCacheBridge(RedisHttpTransport(endpoint_url=endpoint, token=gateway.token, dry_run=False))
        verify_schema(gateway, bridge)
        for storage in ("json", "sqlite"):
            verify_service(gateway, endpoint, evidence / storage, storage)
        operations = list(gateway.operations)
    source = ROOT / "server/server/redis_cache.py"
    (evidence / "verification.json").write_text(json.dumps({
        "passed": True, "wire_validation_type": "fixture-only",
        "service_validation_type": "real-product-path", "wire_checks": checks,
        "owned_http_operations": operations, "service_storage": ["json", "sqlite"],
        "source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
        "boundary": "Actual HTTP byte transport to owned provider-shaped fixture, actual Python TCP auth/privacy/presence/revoke and durable object reconstruction. No hosted Redis, new service PID, physical hardware, desktop, PostgreSQL or whole-stage acceptance."}, indent=2), encoding="utf-8")
    print("[ok] owned cache HTTP byte/error/schema controls and JSON/SQLite TCP authority/durable reload")


if __name__ == "__main__":
    main()
