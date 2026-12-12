"""Owned local TCP/SQLite fixtures; never print bearer credentials.

The restart scenario replaces the actual Python service process, not just an
AuthService object. This does not establish C++ ChatStore recovery acceptance.
"""
from __future__ import annotations

import json
import multiprocessing
import os
import socket
import sys
import tempfile
import threading
from collections.abc import Callable
from contextlib import contextmanager
from pathlib import Path
from typing import Any
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from server.server.app import ServerApplication
from server.server.connection_registry import ConnectionRegistry
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType, make_envelope


class Peer:
    def __init__(self, address):
        self.socket = socket.create_connection(address, timeout=5)
        self.stream = self.socket.makefile('rwb')
        self.pending = []
        self.sequence = 0
        self.credential = ''
        self.actor = ''

    def close(self):
        try:
            self.socket.shutdown(socket.SHUT_WR)
            # Drain queued presence/push frames before closing, so Windows
            # does not reset the peer merely because a fixture left unread data.
            while self.stream.readline(1024 * 1024):
                pass
        except OSError:
            pass
        self.stream.close()
        self.socket.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def read(self):
        line = self.stream.readline(1024 * 1024)
        assert line and line.endswith(b'\n'), 'Missing or oversized local TCP frame'
        return json.loads(line)

    def request(self, kind, payload, *, credential=None, actor=None):
        self.sequence += 1
        correlation = f'connection-fixture-{self.sequence}'
        envelope = make_envelope(kind, correlation_id=correlation, sequence=self.sequence,
                                 session_id=self.credential if credential is None else credential,
                                 actor_user_id=self.actor if actor is None else actor)
        envelope['payload'] = payload
        self.stream.write((json.dumps(envelope, ensure_ascii=False) + '\n').encode('utf-8'))
        self.stream.flush()
        while True:
            response = self.read()
            if response.get('correlation_id') == correlation:
                return response
            self.pending.append(response)

    def login(self, username):
        response = self.request(MessageType.LOGIN_REQUEST, {
            'username': username, 'password': username + '_pw',
            'device_id': 'connection-fixture-' + username})
        assert response['type'] == 'login_response', 'Fixture login failed'
        self.credential = response['payload']['session_id']
        self.actor = response['payload']['user_id']

    def expect_delivery(self, message_id):
        while True:
            response = self.pending.pop(0) if self.pending else self.read()
            if response.get('type') == 'message_deliver' and response['payload']['message_id'] == message_id:
                return response['payload']


def drop_first_reply(server: Any, matches: Callable[[dict], bool], identity: str) -> list[str]:
    dropped: list[str] = []
    lock = threading.Lock()
    original = server.RequestHandlerClass

    class ReplyStream:
        def __init__(self, stream: Any) -> None:
            self.stream = stream

        def write(self, data: bytes) -> int:
            envelope = json.loads(data)
            if matches(envelope):
                with lock:
                    if not dropped:
                        dropped.append(envelope["payload"][identity])
                        return len(data)
            return self.stream.write(data)

        def __getattr__(self, name: str) -> Any:
            return getattr(self.stream, name)

    class Handler(original):
        def setup(self) -> None:
            super().setup()
            self.wfile = ReplyStream(self.wfile)

    server.RequestHandlerClass = Handler
    return dropped


@contextmanager
def local_server(
    app: ServerApplication, configure: Callable[[ThreadedControlPlaneServer], Any] | None = None,
):
    with ThreadedControlPlaneServer(('127.0.0.1', 0), app) as server:
        if configure is not None:
            configure(server)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_address
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), 'Owned TCP fixture failed to stop'


def send(peer, text, **extra):
    response = peer.request(MessageType.MESSAGE_SEND, {
        'conversation_id': 'conv_alice_bob', 'text': text, **extra})
    assert response['type'] == 'message_deliver', 'Real fixture send failed'
    return response['payload']


def test_registry_ownership():
    registry = ConnectionRegistry()
    received = []
    old = lambda message: received.append(('old', message))
    replacement = lambda message: received.append(('new', message))
    registry.register('fixture', old)
    registry.register('fixture', replacement)
    registry.unregister('fixture', old)
    assert registry.push('fixture', {}) and received[-1][0] == 'new', 'Old close removed new writer'
    registry.unregister('fixture')
    assert not registry.push('fixture', {}), 'Explicit revocation stopped removing routes'

    def failing_old(_):
        # Deterministic interleaving: replacement arrives during old write.
        registry.register('fixture', replacement)
        raise OSError('owned fixture write failure')

    registry.register('fixture', failing_old)
    assert not registry.push('fixture', {}), 'Failed write unexpectedly succeeded'
    assert registry.push('fixture', {}) and received[-1][0] == 'new', 'Failed old write removed replacement'
    registry.register('fixture', lambda _: (_ for _ in ()).throw(OSError()))
    assert not registry.push('fixture', {}) and registry.active_sessions() == [], 'Current failed writer not removed'


def test_tcp_resume_and_old_close():
    app = ServerApplication()
    with local_server(app) as address, Peer(address) as alice, Peer(address) as old, Peer(address) as resumed:
        alice.login('alice')
        old.login('bob')
        resumed.credential, resumed.actor = old.credential, old.actor
        old_writer = app.connection_registry._writers[old.credential]
        response = resumed.request(MessageType.CONVERSATION_SYNC, {})
        assert response['type'] == 'conversation_sync', 'Resume failed'
        # An already-bound old socket remains usable for RPC but cannot reclaim push.
        assert old.request(MessageType.CONVERSATION_SYNC, {})['type'] == 'conversation_sync'
        first = send(alice, 'resumed delivery')
        assert resumed.expect_delivery(first['message_id'])['text'] == first['text']
        closed = threading.Event()
        original = app.connection_registry.unregister

        def observe_close(sid, writer=None):
            original(sid, writer)
            if writer is old_writer:
                closed.set()

        app.connection_registry.unregister = observe_close
        old.socket.shutdown(socket.SHUT_WR)
        assert closed.wait(5), 'Original handler did not finish'
        second = send(alice, 'delivery after original connection closed')
        assert resumed.expect_delivery(second['message_id'])['text'] == second['text']


def test_invalid_requests_cannot_steal_route():
    app = ServerApplication()
    with local_server(app) as address, Peer(address) as bob, Peer(address) as other:
        bob.login('bob')
        for sid, actor in [('sess_1', 'u_bob'), (bob.credential, 'u_alice')]:
            response = other.request(MessageType.CONVERSATION_SYNC, {}, credential=sid, actor=actor)
            assert response['type'] == 'error', 'Invalid credential/actor succeeded'
        assert app.connection_registry.push(bob.credential, {'type': 'fixture_delivery', 'payload': {}})
        assert bob.read()['type'] == 'fixture_delivery', 'Error response stole valid route'
        assert app.connection_registry.active_sessions() == [bob.credential], 'Invalid request acquired a route'


def test_registration_and_account_switch():
    app = ServerApplication()
    with local_server(app) as address, Peer(address) as peer:
        response = peer.request(MessageType.REGISTER_REQUEST, {
            'username': 'connection_fixture_new', 'password': 'fixture_password',
            'display_name': 'Fixture', 'device_id': 'connection-fixture-register'})
        assert response['type'] == 'register_response', 'Registration failed'
        registered = response['payload']['session_id']
        assert app.connection_registry.push(registered, {'type': 'fixture_delivery', 'payload': {}})
        assert peer.read()['type'] == 'fixture_delivery', 'Registration did not bind push'
        peer.login('bob')
        assert not app.connection_registry.push(registered, {}), 'Account switch retained previous route'
        assert app.connection_registry.push(peer.credential, {'type': 'fixture_delivery', 'payload': {}})
        assert peer.read()['type'] == 'fixture_delivery', 'Switched account has no route'


def _server_process(pipe, database, blobs, premium_users=(), personal_fault_modes=()):
    try:
        app = ServerApplication(db_file=database, attachment_dir=blobs)
        # Explicit entitlement fixture, applied before serving any real requests.
        for user in premium_users:
            assert user in app.state.users, "Unknown Premium fixture account"
            app.state.account_features[user] = {
                **app.state.account_features.get(user, {}), "premium": True,
            }
        if premium_users:
            app.state.save_runtime_state()
        if personal_fault_modes:
            from scripts.personal_channel_faults import personal_channel_faults
            personal_channel_faults(app, personal_fault_modes,
                                    Path(database).parent / "personal-channel-faults.json")
        with local_server(app) as address:
            pipe.send(('ready', address[1], os.getpid()))
            assert pipe.poll(40), 'Parent fixture did not stop its server'
            assert pipe.recv() == 'stop'
    finally:
        pipe.close()


@contextmanager
def process_server(directory, *, premium_users: tuple[str, ...] = (),
                   personal_fault_modes: tuple[str, ...] = ()):
    context = multiprocessing.get_context('spawn')
    parent, child = context.Pipe()
    process = context.Process(target=_server_process,
                              args=(child, str(directory / 'fixture.sqlite'),
                                    str(directory / 'blobs'), premium_users, personal_fault_modes))
    process.start()
    child.close()
    try:
        assert parent.poll(15), 'Owned service process failed to start'
        kind, port, pid = parent.recv()
        assert kind == 'ready' and pid == process.pid
        yield ('127.0.0.1', port), pid
    finally:
        if process.is_alive():
            parent.send('stop')
        process.join(8)
        if process.is_alive():
            process.terminate()  # Only the child created above.
            process.join(5)
            raise AssertionError('Owned service process failed to stop')
        parent.close()
        assert process.exitcode == 0, 'Owned service process failed'


def test_process_restart_and_incremental_push():
    text = 'fixture \u4e2d\u6587 \U0001f642 "quoted" \\path\nsecond line'
    with tempfile.TemporaryDirectory(prefix='connection-resume-sqlite-') as temp:
        directory = Path(temp)
        with process_server(directory) as (address, old_pid):
            with Peer(address) as alice, Peer(address) as bob:
                alice.login('alice')
                bob.login('bob')
                credentials = [(p.credential, p.actor) for p in (alice, bob)]
                initial = bob.request(MessageType.CONVERSATION_SYNC, {})['payload']
                conversation = next(c for c in initial['conversations'] if c['conversation_id'] == 'conv_alice_bob')
                cursor = conversation['messages'][-1]['message_id']
                version = conversation['version']
            # Bob is offline; the new message must be recovered from persistence.
            with Peer(address) as alice:
                alice.credential, alice.actor = credentials[0]
                assert alice.request(MessageType.CONVERSATION_SYNC, {})['type'] == 'conversation_sync'
                offline = send(alice, text, silent=True, reply_to_message_id=cursor)
        with process_server(directory) as (address, new_pid):
            assert old_pid != new_pid, 'Restart did not replace actual service process'
            with Peer(address) as alice, Peer(address) as bob:
                alice.credential, alice.actor = credentials[0]
                bob.credential, bob.actor = credentials[1]
                response = bob.request(MessageType.CONVERSATION_SYNC, {
                    'cursors': {'conv_alice_bob': cursor}, 'versions': {'conv_alice_bob': version}})
                assert response['type'] == 'conversation_sync', 'Persisted credential failed without new login'
                assert response['payload']['sync_mode'] != 'snapshot', 'Valid cursor silently used full snapshot'
                conversation = next(c for c in response['payload']['conversations'] if c['conversation_id'] == 'conv_alice_bob')
                recovered = [m for m in conversation['messages'] if m['message_id'] == offline['message_id']]
                assert len(recovered) == 1 and recovered[0]['text'] == text, 'Offline UTF-8 message lost or duplicated'
                assert recovered[0]['silent'] and recovered[0]['reply_to_message_id'] == cursor, 'Persisted message metadata lost'
                assert alice.request(MessageType.CONVERSATION_SYNC, {})['type'] == 'conversation_sync'
                fresh = send(alice, 'after actual process restart')
                assert bob.expect_delivery(fresh['message_id'])['text'] == fresh['text'], 'Restarted resumed socket missed new push'


def test_revoke_device_removes_session_and_push_route(*, pg_dsn=None):
    from server.server.redis_cache import FakeRedisTransport, RedisCacheBridge

    with tempfile.TemporaryDirectory(prefix="revoked-device-") as directory:
        options = {"pg_dsn": pg_dsn} if pg_dsn else {"db_file": str(Path(directory) / "state.sqlite")}
        cache = RedisCacheBridge(FakeRedisTransport())
        app = ServerApplication(**options, redis_cache=cache)
        with local_server(app) as address, Peer(address) as owner, Peer(address) as other:
            owner.login("alice")
            login = other.request(MessageType.LOGIN_REQUEST, {
                "username": "alice", "password": "alice_pw", "device_id": "fixture-revoked-device"})
            assert login["type"] == "login_response"
            other.credential, other.actor = login["payload"]["session_id"], "u_alice"
            assert cache.get_session(other.credential) is not None
            assert other.credential in app.connection_registry.active_sessions()

            device_id = "fixture-revoked-device"
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
                denied = owner.request(MessageType.DEVICE_TRUST_UPDATE_REQUEST, {"device_id": device_id, "trusted": False})
                assert denied["type"] == "error" and denied["payload"]["code"] == "unknown"
                denied = owner.request(MessageType.DEVICE_REVOKE_REQUEST, {"device_id": device_id})
                assert denied["type"] == "error" and denied["payload"]["code"] == "unknown"
            assert app.state.devices[device_id].trusted and app.state.devices[device_id].active
            assert other.request(MessageType.CONVERSATION_SYNC, {})["type"] == "conversation_sync"
            assert not any(event["type"] == "session_ended" for event in other.pending)
            assert cache.get_session(other.credential) is not None
            assert other.credential in app.connection_registry.active_sessions()
            assert ServerApplication(**options).state.devices[device_id].active

            revoked = owner.request(MessageType.DEVICE_REVOKE_REQUEST, {"device_id": "fixture-revoked-device"})
            assert revoked["type"] == "device_list_response"
            assert cache.get_session(other.credential) is None
            assert other.credential not in app.connection_registry.active_sessions()
            assert owner.credential in app.connection_registry.active_sessions()
            rejected = other.request(MessageType.CONVERSATION_SYNC, {})
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_session"
            ended, = [event for event in other.pending if event["type"] == "session_ended"]
            assert ended["session_id"] == other.credential and ended["actor_user_id"] == "u_alice"
            assert ended["payload"] == {"reason": "device_revoked"}
            assert not any(event["type"] == "session_ended" for event in owner.pending)
            with Peer(address) as rejoining:
                login_request = {"username": "alice", "password": "alice_pw", "device_id": device_id}
                denied = rejoining.request(MessageType.LOGIN_REQUEST, {**login_request, "password": "incorrect"})
                assert denied["payload"]["code"] == "invalid_credentials" and not app.state.devices[device_id].active
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
                    denied = rejoining.request(MessageType.LOGIN_REQUEST, login_request)
                assert denied["payload"]["code"] == "unknown" and not app.state.devices[device_id].active
                active = rejoining.request(MessageType.LOGIN_REQUEST, login_request)
                assert active["type"] == "login_response" and app.state.devices[device_id].active
                new_session = active["payload"]["session_id"]
                assert new_session != other.credential
                assert other.request(MessageType.CONVERSATION_SYNC, {})["payload"]["code"] == "invalid_session"

        restored = ServerApplication(**options, redis_cache=cache)
        assert other.credential not in restored.state.sessions
        assert owner.credential in restored.state.sessions
        assert new_session in restored.state.sessions and restored.state.devices[device_id].active


def main():
    cases = [test_registry_ownership, test_tcp_resume_and_old_close,
             test_invalid_requests_cannot_steal_route, test_registration_and_account_switch,
             test_process_restart_and_incremental_push, test_revoke_device_removes_session_and_push_route]
    for case in cases:
        case()
        print('[ok] ' + case.__name__)
    print(f'passed {len(cases)}/{len(cases)} connection scenarios; owned fixtures only')


if __name__ == '__main__':
    main()
