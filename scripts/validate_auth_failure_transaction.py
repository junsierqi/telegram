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
from scripts.validate_phone_otp import FakeClock
from server.server.app import ServerApplication
from server.server.crypto import verify_password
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


def check_email_auth_persistence(
    storage: str, mode: str, concurrent: bool, evidence: Path,
) -> dict:
    """Real owned email APIs, failure rollback and unrelated durable snapshots."""
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="email-auth-snapshot-") as directory:
        args = {
            "state_file" if storage == "json" else "db_file": str(Path(directory) / "service")
        }
        def ordered_snapshot(payload: dict) -> dict:
            result = deepcopy(payload)
            result["sessions"].sort(key=lambda record: record["session_id"])
            return result

        clock = FakeClock()
        transport = FakeRedisTransport(clock=clock)
        registration_mail, reset_mail, update_mail = {}, {}, {}
        app = ServerApplication(
            **args, clock=clock, redis_cache=RedisCacheBridge(transport),
            email_sender=registration_mail.__setitem__,
            password_reset_sender=reset_mail.__setitem__,
            email_update_sender=update_mail.__setitem__,
        )
        email, next_email = "owned-original@example.test", "owned-next@example.test"
        password, next_password = "owned-original-password", "owned-next-password"
        device = "owned-email-auth-device"
        resetting = mode == "password-reset"
        with local_server(app) as address, Peer(address) as owner, Peer(address) as recovery, \
                Peer(address) as other_account:
            sent = owner.request(MessageType.EMAIL_REGISTRATION_CODE_REQUEST, {"email": email})
            assert sent["type"] == "email_registration_code_response"
            registered = owner.request(MessageType.REGISTER_REQUEST, {
                "username": email, "password": password, "display_name": "Owned email",
                "device_id": device, "device_label": "Owned desktop", "platform": "desktop",
                "email_code": registration_mail[email],
            })
            assert registered["type"] == "register_response"
            owner.credential = registered["payload"]["session_id"]
            owner.actor = registered["payload"]["user_id"]
            other_account.login("bob")
            secret, _ = app.two_fa_service.begin_enable(owner.actor)
            factor = generate_totp_code(secret, at=clock())
            app.two_fa_service.confirm_enable(owner.actor, factor)
            if resetting:
                sent = recovery.request(MessageType.EMAIL_PASSWORD_RESET_CODE_REQUEST, {
                    "email": email,
                })
                assert sent["type"] == "email_password_reset_code_response"
                request_kind = MessageType.EMAIL_PASSWORD_RESET_REQUEST
                payload = {"email": email, "email_code": reset_mail[email],
                           "new_password": next_password, "two_fa_code": factor}
                requester = recovery
            else:
                sent = owner.request(MessageType.EMAIL_ADDRESS_UPDATE_CODE_REQUEST, {
                    "email": next_email,
                })
                assert sent["type"] == "email_address_update_code_response"
                request_kind = MessageType.EMAIL_ADDRESS_UPDATE_REQUEST
                payload = {"email": next_email, "email_code": update_mail[next_email],
                           "password": password, "two_fa_code": factor}
                requester = owner
            assert owner.request(
                MessageType.SESSION_INFO_REQUEST, {}
            )["type"] == "session_info_response"
            app.state.save_runtime_state()
            before = ordered_snapshot(app.state._runtime_payload())
            changed = deepcopy(before)
            changed["sessions"][0]["last_seen_at"] += 1
            assert ordered_snapshot(changed) != before, "Changed session value escaped snapshot comparison"
            previous_device = asdict(app.state.devices[device])
            cached = {key: transport.get(key) for key in transport.keys()}
            registered_sessions = set(app.connection_registry.active_sessions())
            before_password_hash = app.state.users[owner.actor].password_hash
            entered, release = threading.Event(), threading.Event()
            save_started, save_finished = threading.Event(), threading.Event()
            responses, errors = [], []
            original_save = app.state.save_runtime_state

            def fail_save() -> None:
                user = app.state.users[owner.actor]
                if resetting:
                    assert user.password_hash != before_password_hash
                    assert owner.credential not in app.state.sessions
                else:
                    assert user.email == next_email
                entered.set()
                assert release.wait(10), "Owned email mutation barrier was not released"
                raise OSError("Owned email mutation pre-write failure")

            def mutate_failed() -> None:
                try:
                    responses.append(requester.request(request_kind, payload))
                except Exception as error:
                    errors.append(type(error).__name__)

            def save_other() -> None:
                try:
                    save_started.set()
                    original_save()
                    save_finished.set()
                except Exception as error:
                    errors.append(type(error).__name__)

            with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
                worker = threading.Thread(target=mutate_failed)
                other = threading.Thread(target=save_other) if concurrent else None
                worker.start()
                try:
                    assert entered.wait(5), "Actual email mutation did not reach staged persistence"
                    if other:
                        other.start()
                        assert save_started.wait(5)
                        assert not save_finished.wait(0.15), (
                            "Snapshot published failed email mutation"
                        )
                finally:
                    release.set()
                    worker.join(10)
                    if other and other.ident is not None:
                        other.join(10)
                assert not worker.is_alive() and (not other or not other.is_alive())
            assert not errors, errors
            assert len(responses) == 1 and responses[0]["type"] == "error"
            assert responses[0]["payload"]["code"] == "unknown"
            assert not concurrent or save_finished.is_set()
            assert ordered_snapshot(app.state._runtime_payload()) == before, (
                "Failed email mutation changed runtime"
            )
            assert {key: transport.get(key) for key in transport.keys()} == cached
            assert set(app.connection_registry.active_sessions()) == registered_sessions
            assert owner.request(
                MessageType.SESSION_INFO_REQUEST, {}
            )["type"] == "session_info_response"
            assert not any(event["type"] == "session_ended" for event in owner.pending)
            restored = ServerApplication(**args, clock=clock)
            for name in AUTH_COLLECTIONS:
                assert ordered_snapshot(restored.state._runtime_payload())[name] == before[name]
            assert restored.state.users[owner.actor].email == email
            assert verify_password(password, restored.state.users[owner.actor].password_hash)
            accepted = requester.request(request_kind, payload)
            assert accepted["type"] == (
                "email_password_reset_response" if resetting else "email_address_update_response"
            )
            assert asdict(app.state.devices[device]) == previous_device
            if resetting:
                assert accepted["payload"]["revoked_sessions"] == 1
                assert app.state.users[owner.actor].email == email
                assert app.state.users[owner.actor].password_hash != before_password_hash
                assert app.auth_service._cache.get_session(owner.credential) is None
                assert owner.credential not in app.connection_registry.active_sessions()
                denied = owner.request(MessageType.SESSION_INFO_REQUEST, {})
                assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session"
                ended = [event for event in owner.pending if event["type"] == "session_ended"]
                assert len(ended) == 1 and ended[0]["payload"] == {"reason": "password_reset"}
                assert not any(event["type"] == "session_ended" for event in other_account.pending)
            else:
                assert accepted["payload"]["email"] == next_email
                assert app.state.users[owner.actor].password_hash == before_password_hash
                assert owner.request(
                    MessageType.SESSION_INFO_REQUEST, {}
                )["type"] == "session_info_response"
                assert set(app.connection_registry.active_sessions()) == registered_sessions
                assert not any(event["type"] == "session_ended" for event in owner.pending)
            assert other_account.request(
                MessageType.SESSION_INFO_REQUEST, {}
            )["type"] == "session_info_response"
            reused = requester.request(request_kind, payload)
            assert reused["type"] == "error" and reused["payload"]["code"] == "invalid_email_code"
        restored = ServerApplication(**args, clock=clock)
        with local_server(restored) as restored_address, Peer(restored_address) as login:
            denied = login.request(MessageType.LOGIN_REQUEST, {
                "username": email, "password": password, "device_id": device,
                "two_fa_code": factor,
            })
            assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_credentials"
            accepted = login.request(MessageType.LOGIN_REQUEST, {
                "username": email if resetting else next_email,
                "password": next_password if resetting else password,
                "device_id": device, "two_fa_code": factor,
            })
            assert accepted["type"] == "login_response"
            assert accepted["payload"]["user_id"] == owner.actor
            login.credential, login.actor = accepted["payload"]["session_id"], owner.actor
            assert login.request(
                MessageType.SESSION_INFO_REQUEST, {}
            )["type"] == "session_info_response"
            old = login.request(
                MessageType.SESSION_INFO_REQUEST, {}, credential=owner.credential,
            )
            if resetting:
                assert old["type"] == "error" and old["payload"]["code"] == "invalid_session"
            else:
                assert old["type"] == "session_info_response"
            assert asdict(restored.state.devices[device]) == previous_device
        row = {
            "storage": storage, "mode": mode, "concurrent_save": concurrent, "passed": True,
            "runtime_and_durable_rollback": True, "failed_cache_registry_unchanged": True,
            "no_failed_session_ended_event": True, "same_code_retry": True,
            "successful_reopened_password_email_session_authority": True,
            "boundary": ("Owned TCP/outboxes/factor clock/FakeRedis/pre-write barrier; "
                         "reopened authority is same-process, no external delivery "
                         "or distinct-process claim."),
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
        email_rows = []
        for storage in ("json", "sqlite"):
            for mode in ("password-reset", "email-update"):
                for concurrent in (False, True):
                    label = mode + ("-concurrent" if concurrent else "-serial")
                    email_rows.append(check_email_auth_persistence(
                        storage, mode, concurrent, evidence / storage / label,
                    ))
                    print(f"[ok] email auth persistence {storage} {label}")
        assert len(email_rows) == 8 and all(row["passed"] for row in email_rows)
        (evidence / "email-verification.json").write_text(json.dumps({
            "passed": True, "cases": email_rows,
            "boundary": ("Eight real TCP JSON/SQLite reset/update transaction cases; "
                         "owned outboxes/factor clock/FakeRedis/pre-write failure/barriers, "
                         "original four factors and sixteen login/register cases kept separately."),
        }, indent=2), encoding="utf-8")
        print("passed 8/8 email auth persistence scenarios")


if __name__ == '__main__':
    main()
