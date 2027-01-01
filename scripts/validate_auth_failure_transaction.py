"""Failed password-login factors must not reach issuer, cache or persistence.

Only owned fixture accounts, JSON/SQLite and FakeRedis are used. Never print
the fixture enrollment secret, code or bearer credential.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
from dataclasses import asdict
import json
from pathlib import Path
import sys
import tempfile
import threading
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


AUTH_COLLECTIONS = ("users", "devices", "sessions")


def check_auth_persistence(
    storage: str, mode: str, concurrent: bool, evidence: Path,
) -> dict:
    """Real owned TCP with a pre-write failure and concurrent snapshot barrier."""
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="auth-snapshot-") as directory:
        args = {
            "state_file" if storage == "json" else "db_file": str(Path(directory) / "service")
        }
        transport = FakeRedisTransport()
        mailbox = {}
        app = ServerApplication(
            **args, redis_cache=RedisCacheBridge(transport), email_sender=mailbox.__setitem__,
        )
        device = "owned-auth-snapshot-device"
        old_session = ""
        previous_device = None
        with local_server(app) as address, Peer(address) as retained:
            retained.login("alice")
            if mode in ("active-device", "revoked-device"):
                with Peer(address) as target:
                    response = target.request(MessageType.LOGIN_REQUEST, {
                        "username": "alice", "password": "alice_pw", "device_id": device,
                    })
                    assert response["type"] == "login_response"
                    old_session = response["payload"]["session_id"]
                    target.credential = old_session
                    target.actor = response["payload"]["user_id"]
                    assert target.request(
                        MessageType.SESSION_INFO_REQUEST, {}
                    )["type"] == "session_info_response"
                    if mode == "revoked-device":
                        response = retained.request(MessageType.DEVICE_TRUST_UPDATE_REQUEST, {
                            "device_id": device, "trusted": False,
                        })
                        assert response["type"] == "device_list_response"
                        response = retained.request(MessageType.DEVICE_REVOKE_REQUEST, {
                            "device_id": device,
                        })
                        assert response["type"] == "device_list_response"
                        denied = target.request(MessageType.SESSION_INFO_REQUEST, {})
                        assert denied["type"] == "error"
                        assert denied["payload"]["code"] == "invalid_session"
                previous_device = asdict(app.state.devices[device])
                assert previous_device["active"] == (mode == "active-device")

            secret = None if mode == "registration" else enable(app)
            registration = mode == "registration"
            email = "owned-snapshot@example.test"
            if registration:
                with Peer(address) as requester:
                    response = requester.request(MessageType.EMAIL_REGISTRATION_CODE_REQUEST, {
                        "email": email,
                    })
                assert response["type"] == "email_registration_code_response"
                assert email in mailbox
            app.state.save_runtime_state()
            before = deepcopy(app.state._runtime_payload())
            cached = {key: transport.get(key) for key in transport.keys()}
            entered, release = threading.Event(), threading.Event()
            save_started, save_finished = threading.Event(), threading.Event()
            faulted = threading.Event()
            responses, errors = [], []
            operation = "persist_session" if mode == "active-device" else "save_runtime_state"

            def request_payload() -> dict:
                if registration:
                    return {
                        "username": email, "password": "owned-snapshot-password",
                        "display_name": "Owned snapshot", "device_id": device,
                        "device_label": "Owned desktop", "platform": "desktop",
                        "email_code": mailbox[email],
                    }
                return {
                    "username": "alice", "password": "alice_pw", "device_id": device,
                    "two_fa_code": generate_totp_code(secret),
                }

            def fail_write(*_args, **_kwargs) -> None:
                faulted.set()
                entered.set()
                assert release.wait(10), "Owned authentication barrier was not released"
                raise OSError("Owned authentication pre-write failure")

            def authenticate_failed() -> None:
                try:
                    with Peer(address) as peer:
                        responses.append(peer.request(
                            MessageType.REGISTER_REQUEST if registration
                            else MessageType.LOGIN_REQUEST,
                            request_payload(),
                        ))
                except Exception as error:
                    errors.append(type(error).__name__)

            original_save = app.state.save_runtime_state

            def save_other() -> None:
                try:
                    save_started.set()
                    original_save()
                    save_finished.set()
                except Exception as error:
                    errors.append(type(error).__name__)

            with patch.object(app.state, operation, side_effect=fail_write):
                worker = threading.Thread(target=authenticate_failed)
                other = threading.Thread(target=save_other) if concurrent else None
                worker.start()
                try:
                    assert entered.wait(5), "Real authentication did not reach persistence"
                    if other:
                        other.start()
                        assert save_started.wait(5)
                        assert not save_finished.wait(0.15), (
                            "Snapshot published staged authentication"
                        )
                finally:
                    release.set()
                    worker.join(10)
                    if other and other.ident is not None:
                        other.join(10)
                assert not worker.is_alive() and (not other or not other.is_alive())
            assert faulted.is_set() and not errors, errors
            assert len(responses) == 1 and responses[0]["type"] == "error"
            assert responses[0]["payload"]["code"] == "unknown"
            assert app.state._runtime_payload() == before, (
                "Failed authentication changed runtime state"
            )
            assert {key: transport.get(key) for key in transport.keys()} == cached
            assert not concurrent or save_finished.is_set()
            restored = ServerApplication(**args)
            for name in AUTH_COLLECTIONS:
                assert restored.state._runtime_payload()[name] == before[name], (
                    "Failed auth reached durable storage"
                )
            if previous_device is not None:
                assert asdict(app.state.devices[device]) == previous_device

            with Peer(address) as retry:
                accepted = retry.request(
                    MessageType.REGISTER_REQUEST if registration else MessageType.LOGIN_REQUEST,
                    request_payload(),
                )
                assert accepted["type"] == (
                    "register_response" if registration else "login_response"
                )
                current_session = accepted["payload"]["session_id"]
                current_owner = accepted["payload"]["user_id"]
                retry.credential, retry.actor = current_session, current_owner
                assert retry.request(
                    MessageType.SESSION_INFO_REQUEST, {}
                )["type"] == "session_info_response"
                assert app.state.devices[device].active
                assert len(app.state.sessions) == len(before["sessions"]) + 1
                assert len(app.state.users) == len(before["users"]) + int(registration)
                assert len(app.state.devices) == len(before["devices"]) + int(
                    mode in ("new-device", "registration")
                )
                assert app.auth_service._cache.get_session(current_session) is not None
                if previous_device is not None:
                    expected_device = dict(previous_device, active=True)
                    assert asdict(app.state.devices[device]) == expected_device
                if mode == "revoked-device":
                    denied = retry.request(
                        MessageType.SESSION_INFO_REQUEST, {}, credential=old_session,
                    )
                    assert denied["type"] == "error"
                    assert denied["payload"]["code"] == "invalid_session"
                if registration:
                    reused = retry.request(MessageType.REGISTER_REQUEST, request_payload())
                    assert reused["type"] == "error"
                    assert reused["payload"]["code"] == "invalid_email_code"
            restored = ServerApplication(**args)
            assert restored.auth_service.resolve_session(current_session).user_id == current_owner
            assert restored.state.devices[device].active
            if mode == "revoked-device":
                expect_error(
                    lambda: restored.auth_service.resolve_session(old_session),
                    ErrorCode.INVALID_SESSION,
                )
            with local_server(restored) as restored_address, Peer(restored_address) as resumed:
                resumed.credential, resumed.actor = current_session, current_owner
                assert resumed.request(
                    MessageType.SESSION_INFO_REQUEST, {}
                )["type"] == "session_info_response"
        row = {
            "storage": storage, "mode": mode, "concurrent_save": concurrent,
            "passed": True, "runtime_and_durable_rollback": True,
            "failed_cache_unchanged": True, "retry_and_reopened_tcp_session_info": True,
            "boundary": ("Owned TCP, pre-write OSError/barrier, email outbox and FakeRedis; "
                         "no external provider or distinct-process claim."),
        }
        (evidence / "verification.json").write_text(json.dumps(row, indent=2), encoding="utf-8")
        return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    cases = [test_direct_issuer_boundary, lambda: test_real_tcp_storage('json'),
             lambda: test_real_tcp_storage('sqlite'), test_legacy_and_disabled_compatibility]
    for index, case in enumerate(cases, 1):
        case()
        print(f'[ok] auth factor transaction scenario {index}')
    print('passed 4/4; actual TCP/JSON/SQLite and explicit FakeRedis/issuer fixtures')
    with tempfile.TemporaryDirectory(prefix="auth-snapshot-evidence-") as temporary:
        evidence = args.evidence_dir or Path(temporary) / "evidence"
        evidence.mkdir(parents=True, exist_ok=False)
        rows = []
        for storage in ("json", "sqlite"):
            for mode in ("new-device", "active-device", "revoked-device", "registration"):
                for concurrent in (False, True):
                    label = mode + ("-concurrent" if concurrent else "-serial")
                    rows.append(check_auth_persistence(
                        storage, mode, concurrent, evidence / storage / label,
                    ))
                    print(f"[ok] auth persistence {storage} {label}")
        assert len(rows) == 16 and all(row["passed"] for row in rows)
        (evidence / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_factor_scenarios": 4,
            "boundary": ("Original four cases plus16 real TCP JSON/SQLite persistence cases; "
                         "owned save/barrier/email/cache controls, reopened authority, "
                         "no external or distinct-process claim."),
        }, indent=2), encoding="utf-8")
        print("passed 16/16 auth persistence scenarios; original four factor cases retained")


if __name__ == '__main__':
    main()
