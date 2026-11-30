"""Real local TCP and isolated credential/persistence regression checks.

All accounts and state below are disposable fixtures. Never print credentials.
"""
from __future__ import annotations

from contextlib import contextmanager
from copy import deepcopy
from dataclasses import replace
import json
from pathlib import Path
import re
import secrets
import socket
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError, make_envelope
from server.server.redis_cache import FakeRedisTransport, RedisCacheBridge


def login(app: ServerApplication, user: str = 'alice', device: str = 'credential-fixture') -> dict:
    return app.auth_service.login(user, user + '_pw', device)


def valid_token(value: str) -> bool:
    # Server issuer contract only; application clients must treat it as opaque.
    return re.fullmatch(r'sess_v2_[A-Za-z0-9_-]{43}', value) is not None


def expect_error(operation, code: ErrorCode) -> None:
    try:
        operation()
    except ServiceError as error:
        assert error.code == code, 'Unexpected typed credential failure'
    else:
        raise AssertionError('An invalid credential/issuance operation succeeded')


def maps(app: ServerApplication) -> tuple:
    return deepcopy((app.state.users, app.state.devices, app.state.sessions))


def test_login_and_registration_use_secure_opaque_ids() -> None:
    app = ServerApplication()
    with patch('server.server.services.auth.secrets.token_urlsafe', wraps=secrets.token_urlsafe) as entropy:
        issued = [login(app, device=f'credential-{i}')['session_id'] for i in range(8)]
        registered = app.auth_service.register(username='credential_user', password='fixture_password',
                                               display_name='Fixture', device_id='credential-register')
        issued.append(registered['session_id'])
        assert all(call.args == (32,) for call in entropy.call_args_list), 'Entropy size changed'
    assert len(set(issued)) == len(issued) and all(valid_token(sid) for sid in issued), 'Credential issuance is not unique/opaque'
    assert app.auth_service.resolve_session(registered['session_id']).user_id == registered['user_id']


def test_collision_retries_without_overwriting_owner() -> None:
    app = ServerApplication()
    with patch('server.server.services.auth.secrets.token_urlsafe', return_value='A' * 43):
        first = login(app, device='collision-alice')
    with patch('server.server.services.auth.secrets.token_urlsafe', side_effect=['A' * 43, 'B' * 43]):
        second = login(app, 'bob', 'collision-bob')
    assert first['session_id'] != second['session_id'], 'Collision reused credential'
    assert app.auth_service.resolve_session(first['session_id']).user_id == 'u_alice'
    assert app.auth_service.resolve_session(second['session_id']).user_id == 'u_bob'
    before = maps(app)
    with patch('server.server.services.auth.secrets.token_urlsafe', return_value='A' * 43) as entropy:
        expect_error(lambda: login(app, device='not-created-after-collision'), ErrorCode.UNKNOWN)
        assert 1 < entropy.call_count <= 16, 'Collision exhaustion is not bounded'
    assert maps(app) == before, 'Collision failure partially created auth state'


def test_entropy_failure_does_not_create_login_or_registration_state() -> None:
    app = ServerApplication()
    before = maps(app)
    with patch('server.server.services.auth.secrets.token_urlsafe', side_effect=OSError('fixture entropy unavailable')):
        expect_error(lambda: login(app, device='not-created-after-rng-failure'), ErrorCode.UNKNOWN)
        expect_error(lambda: app.auth_service.register(username='rng_failure_user', password='fixture_password',
                                                       display_name='Fixture', device_id='rng-failure-device'),
                     ErrorCode.UNKNOWN)
    assert maps(app) == before, 'Entropy failure partially created auth state'


def test_legacy_cached_and_invalid_credentials_are_denied() -> None:
    cache = RedisCacheBridge(FakeRedisTransport())
    cache.set_session('sess_1', user_id='u_bob', device_id='fixture-cached-device', last_seen_at=1000.0)
    app = ServerApplication(redis_cache=cache)
    for value in ('sess_1', 'sess_999', '', None, 17, 'sess_v2_' + 'Z' * 43):
        expect_error(lambda value=value: app.auth_service.resolve_session(value), ErrorCode.INVALID_SESSION)


def check_persisted_credentials(mode: str) -> None:
    with tempfile.TemporaryDirectory(prefix='session-credential-persistence-') as temp:
        path = Path(temp) / ('runtime.sqlite' if mode == 'sqlite' else 'runtime.json')
        args = {'db_file': str(path)} if mode == 'sqlite' else {'state_file': str(path)}
        app = ServerApplication(**args)
        session = login(app, device='persisted-credential')
        app.state.sessions['sess_17'] = replace(app.state.sessions[session['session_id']], session_id='sess_17')
        app.state.save_runtime_state()
        users = set(app.state.users)
        conversations = deepcopy(app.state.conversations)
        restored = ServerApplication(**args)
        assert restored.auth_service.resolve_session(session['session_id']).user_id == session['user_id'], 'Opaque session failed restart'
        expect_error(lambda: restored.auth_service.resolve_session('sess_17'), ErrorCode.INVALID_SESSION)
        assert set(restored.state.users) == users and restored.state.conversations == conversations, 'Legacy refusal removed account/message data'
        next_session = login(restored, device='credential-after-restart')
        assert valid_token(next_session['session_id']) and next_session['session_id'] != session['session_id']


@contextmanager
def local_server(app: ServerApplication):
    server = ThreadedControlPlaneServer(('127.0.0.1', 0), app)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield server.server_address
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)
        assert not thread.is_alive(), 'Owned fixture server did not stop'


def rpc(stream, envelope: dict) -> dict:
    stream.write((json.dumps(envelope) + '\n').encode('utf-8'))
    stream.flush()
    response = stream.readline(1024 * 1024)
    assert response, 'Local fixture response missing'
    return json.loads(response)


def test_actual_tcp_guess_actor_and_legitimate_reconnection() -> None:
    with tempfile.TemporaryDirectory(prefix='session-credential-tcp-') as temp:
        app = ServerApplication(db_file=str(Path(temp) / 'runtime.sqlite'), attachment_dir=str(Path(temp) / 'blobs'))
        with local_server(app) as address:
            with socket.create_connection(address, timeout=5) as logged_socket, socket.create_connection(address, timeout=5) as other_socket:
                with logged_socket.makefile('rwb') as logged, other_socket.makefile('rwb') as independent:
                    response = rpc(logged, {**make_envelope(MessageType.LOGIN_REQUEST, correlation_id='credential-login', sequence=1),
                                           'payload': {'username': 'bob', 'password': 'bob_pw', 'device_id': 'tcp-credential'}})
                    assert response['type'] == 'login_response', 'Fixture login failed'
                    credential = response['payload']['session_id']
                    assert valid_token(credential)
                    def sync(sid: str, actor: str, seq: int) -> dict:
                        return rpc(independent, {**make_envelope(MessageType.CONVERSATION_SYNC,
                                   correlation_id=f'credential-sync-{seq}', session_id=sid, actor_user_id=actor, sequence=seq), 'payload': {}})
                    guessed = sync('sess_1', 'u_bob', 2)
                    assert guessed['type'] == 'error' and guessed['payload']['code'] == ErrorCode.INVALID_SESSION.value, 'An independent connection guessed an account credential'
                    mismatch = sync(credential, 'u_alice', 3)
                    assert mismatch['type'] == 'error' and mismatch['payload']['code'] == ErrorCode.SESSION_ACTOR_MISMATCH.value, 'Credential actor binding failed'
                    resumed = sync(credential, 'u_bob', 4)
                    assert resumed['type'] == 'conversation_sync' and resumed['payload']['conversations'], 'A legitimately issued credential cannot be reused on another connection'


def main() -> None:
    cases = [test_login_and_registration_use_secure_opaque_ids,
             test_collision_retries_without_overwriting_owner,
             test_entropy_failure_does_not_create_login_or_registration_state,
             test_legacy_cached_and_invalid_credentials_are_denied,
             lambda: check_persisted_credentials('json'),
             lambda: check_persisted_credentials('sqlite'),
             test_actual_tcp_guess_actor_and_legitimate_reconnection]
    for index, case in enumerate(cases, 1):
        case()
        print(f'[ok] credential scenario {index}')
    print(f'passed {len(cases)}/{len(cases)} credential scenarios; local fixtures only')


if __name__ == '__main__':
    main()
