"""Failed password-login factors must not reach issuer, cache or persistence.

Only owned fixture accounts, JSON/SQLite and FakeRedis are used. Never print
the fixture enrollment secret, code or bearer credential.
"""
from __future__ import annotations

from copy import deepcopy
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.redis_cache import FakeRedisTransport, RedisCacheBridge
from server.server.services.two_fa import generate_totp_code


def expect_error(operation, code):
    try:
        operation()
    except ServiceError as error:
        assert error.code == code, 'Authentication failure precedence changed'
    else:
        raise AssertionError('Required authentication factor was bypassed')


def enable(app, *, at=None):
    secret, _ = app.two_fa_service.begin_enable('u_alice')
    app.two_fa_service.confirm_enable('u_alice', generate_totp_code(secret, at=at))
    return secret


def test_direct_issuer_boundary():
    at = 1700000000.0
    transport = FakeRedisTransport()
    app = ServerApplication(clock=lambda: at, redis_cache=RedisCacheBridge(transport))
    secret = enable(app, at=at)
    before = deepcopy(app.state._runtime_payload())
    keys = transport.keys()
    with patch.object(app.auth_service, '_new_session_id', side_effect=AssertionError('Rejected factor reached credential issuer')):
        expect_error(lambda: app.auth_service.login('alice', 'alice_pw', 'must-not-create'), ErrorCode.TWO_FA_REQUIRED)
        expect_error(lambda: app.auth_service.login('alice', 'alice_pw', 'must-not-create', two_fa_code='invalid'), ErrorCode.INVALID_TWO_FA_CODE)
        expect_error(lambda: app.auth_service.login('alice', 'wrong_password', 'must-not-create'), ErrorCode.INVALID_CREDENTIALS)
        expect_error(lambda: app.auth_service.login('nonexistent_fixture_user', 'alice_pw', 'must-not-create'), ErrorCode.INVALID_CREDENTIALS)
    assert app.state._runtime_payload() == before and transport.keys() == keys, 'Rejected factor changed auth state/cache'
    valid = app.auth_service.login('alice', 'alice_pw', 'legitimate-factor-device',
                                   two_fa_code=generate_totp_code(secret, at=at))
    assert app.auth_service.resolve_session(valid['session_id']).user_id == 'u_alice', 'Valid factor not issued'
    assert set(app.state.devices) - {d['device_id'] for d in before['devices']} == {'legitimate-factor-device'}
    assert len(app.state.sessions) == len(before['sessions']) + 1, 'Valid factor issued wrong number of sessions'


def test_real_tcp_storage(mode):
    with tempfile.TemporaryDirectory(prefix='auth-factor-transaction-') as temp:
        args = {'state_file': str(Path(temp) / 'fixture.json')} if mode == 'json' else {'db_file': str(Path(temp) / 'fixture.sqlite')}
        transport = FakeRedisTransport()
        app = ServerApplication(**args, redis_cache=RedisCacheBridge(transport))
        with local_server(app) as address, Peer(address) as peer:
            peer.login('alice')
            secret = enable(app)
            before = deepcopy(app.state._runtime_payload())
            keys = set(transport.keys())
            # New and already-known device must both remain unchanged on denial.
            for device in ('must-not-create-new-device', 'connection-fixture-alice'):
                for code, expected in [(None, 'two_fa_required'), ('invalid', 'invalid_two_fa_code')]:
                    payload = {'username': 'alice', 'password': 'alice_pw', 'device_id': device}
                    if code is not None:
                        payload['two_fa_code'] = code
                    with patch.object(app.auth_service, '_new_session_id', side_effect=AssertionError('Rejected TCP factor reached issuer')):
                        denied = peer.request(MessageType.LOGIN_REQUEST, payload)
                    assert denied['type'] == 'error' and denied['payload']['code'] == expected, 'TCP factor denial changed'
                    assert app.state._runtime_payload() == before, 'Denied request changed in-memory account/device/session'
                    assert set(transport.keys()) == keys, 'Denied request wrote auth/presence cache keys'
                    restored = ServerApplication(**args)
                    assert restored.state._runtime_payload() == before, 'Denied request changed authoritative storage'
            for device, operation in [('failed-write-device', 'save_runtime_state'),
                                      ('connection-fixture-alice', 'persist_session')]:
                with patch.object(app.state, operation, side_effect=OSError('fixture persistence failure')):
                    denied = peer.request(MessageType.LOGIN_REQUEST, {
                        'username': 'alice', 'password': 'alice_pw', 'device_id': device,
                        'two_fa_code': generate_totp_code(secret)})
                assert denied['type'] == 'error' and denied['payload']['code'] == 'unknown'
                assert app.state._runtime_payload() == before and set(transport.keys()) == keys
                assert ServerApplication(**args).state._runtime_payload() == before
            response = peer.request(MessageType.LOGIN_REQUEST, {
                'username': 'alice', 'password': 'alice_pw', 'device_id': 'accepted-factor-device',
                'two_fa_code': generate_totp_code(secret)})
            assert response['type'] == 'login_response', 'Correct factor login failed'
            credential = response['payload']['session_id']
            assert app.auth_service.resolve_session(credential).user_id == 'u_alice', 'Accepted factor has no valid credential'
            assert len(app.state.sessions) == len(before['sessions']) + 1
            assert set(app.state.devices) - {d['device_id'] for d in before['devices']} == {'accepted-factor-device'}
        restored = ServerApplication(**args)
        assert restored.auth_service.resolve_session(credential).user_id == 'u_alice', 'Accepted credential failed restart'
        assert restored.two_fa_service.is_enabled('u_alice'), 'Factor configuration did not survive successful login'


def test_legacy_and_disabled_compatibility():
    app = ServerApplication()
    # The historical three-positional-argument service API remains usable.
    result = app.auth_service.login('alice', 'alice_pw', 'legacy-device')
    assert result['session_id'] and result['user_id'] == 'u_alice'
    secret = enable(app)
    app.two_fa_service.disable('u_alice', generate_totp_code(secret))
    result = app.auth_service.login('alice', 'alice_pw', 'disabled-factor-device')
    assert app.auth_service.resolve_session(result['session_id']).user_id == 'u_alice'


def main():
    cases = [test_direct_issuer_boundary, lambda: test_real_tcp_storage('json'),
             lambda: test_real_tcp_storage('sqlite'), test_legacy_and_disabled_compatibility]
    for index, case in enumerate(cases, 1):
        case()
        print(f'[ok] auth factor transaction scenario {index}')
    print('passed 4/4; actual TCP/JSON/SQLite and explicit FakeRedis/issuer fixtures')


if __name__ == '__main__':
    main()
