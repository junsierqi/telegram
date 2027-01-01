"""Real phone authentication rollback/retry over owned TCP and durable stores.

SMS delivery, one failed write and the concurrent-save barrier are explicit
fixtures. No user accounts, external SMS or bearer credentials are printed.
"""
from __future__ import annotations

import argparse
from collections.abc import Callable
from copy import deepcopy
from dataclasses import asdict
import json
from pathlib import Path
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.phone_otp import MAX_VERIFY_ATTEMPTS, MockSender
from server.server.services.rate_limiter import RateLimiter
from server.server.services.two_fa import generate_totp_code

PHONE = "+15550000101"
AUTH_COLLECTIONS = ("users", "devices", "sessions")


def revoke_phone_device(
    app: ServerApplication, address: tuple[str, int], device_id: str, *,
    two_fa_secret: str | None = None, clock: Callable[[], float] | None = None,
) -> tuple[str, dict]:
    """Authenticate two owned devices and revoke the actual target over TCP."""
    sender = app.phone_otp_service.sender
    assert isinstance(sender, MockSender)

    def sign_in(peer: Peer, selected: str) -> None:
        response = peer.request(T.PHONE_OTP_REQUEST, {"phone_number": PHONE})
        assert response["type"] == "phone_otp_request_response"
        issued = sender.latest_for(PHONE)
        assert issued is not None
        response = peer.request(T.PHONE_OTP_VERIFY_REQUEST, {
            "phone_number": PHONE, "code": issued.code, "device_id": selected,
            "two_fa_code": generate_totp_code(two_fa_secret, at=clock() if clock else None)
            if two_fa_secret else "",
        })
        assert response["type"] == "phone_otp_verify_response"
        peer.credential = response["payload"]["session_id"]
        peer.actor = response["payload"]["user_id"]
        assert peer.request(T.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"

    with Peer(address) as target:
        sign_in(target, device_id)
        original = target.credential
        with Peer(address) as other:
            sign_in(other, device_id + "-revoker")
            assert other.actor == target.actor
            response = other.request(T.DEVICE_TRUST_UPDATE_REQUEST, {
                "device_id": device_id, "trusted": False,
            })
            assert response["type"] == "device_list_response"
            response = other.request(T.DEVICE_REVOKE_REQUEST, {"device_id": device_id})
            assert response["type"] == "device_list_response"
        record = app.state.devices[device_id]
        assert not record.active and not record.trusted
        assert not any(session.device_id == device_id for session in app.state.sessions.values())
        assert not any(token.device_id == device_id for token in app.state.push_tokens)
        denied = target.request(T.SESSION_INFO_REQUEST, {})
        assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session"
        return original, asdict(record)


def verify(storage: str, mode: str, concurrent: bool, evidence: Path) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="phone-atomic-") as directory:
        args = {
            "state_file" if storage == "json" else "db_file": str(Path(directory) / "service")
        }
        sender = MockSender()
        app = ServerApplication(**args, phone_otp_sender=sender)
        secret = None
        owner = ""
        if mode != "new-owner":
            app.phone_otp_service.request_code(PHONE)
            user, _, created = app.phone_otp_service.verify_code(
                PHONE, sender.latest_for(PHONE).code, device_id="phone-existing-device"
            )
            assert created
            owner = user.user_id
            secret, _ = app.two_fa_service.begin_enable(owner)
            app.two_fa_service.confirm_enable(owner, generate_totp_code(secret))
        device = "phone-existing-device" if mode in ("existing-device", "revoked-device") else "phone-new-device"
        with local_server(app) as address, Peer(address) as retained:
            retained.login("alice")
            revoked_session = ""
            device_before = None
            if mode == "revoked-device":
                revoked_session, device_before = revoke_phone_device(
                    app, address, device, two_fa_secret=secret,
                )
            with Peer(address) as requester:
                challenge = requester.request(T.PHONE_OTP_REQUEST, {"phone_number": PHONE})
            assert challenge["type"] == "phone_otp_request_response"
            code = sender.latest_for(PHONE).code
            before = deepcopy(app.state._runtime_payload())
            original_sessions = set(app.state.sessions)
            entered = threading.Event()
            release = threading.Event()
            save_started = threading.Event()
            save_finished = threading.Event()
            faulted = threading.Event()
            responses = []
            errors = []
            write = app.state._write_runtime_state

            def fail_once() -> None:
                if not faulted.is_set():
                    faulted.set()
                    entered.set()
                    assert release.wait(10), "Owned write barrier was not released"
                    raise OSError("Owned phone persistence failure")
                write()

            def payload() -> dict:
                return {
                    "phone_number": PHONE,
                    "code": code,
                    "device_id": device,
                    "display_name": "Phone owner",
                    "two_fa_code": generate_totp_code(secret) if secret else "",
                }

            if mode == "revoked-device":
                attempts = [
                    (dict(payload(), code="not-a-code"), "invalid_otp_code"),
                    (dict(payload(), two_fa_code=""), "two_fa_required"),
                    (dict(payload(), two_fa_code="not-a-code"), "invalid_two_fa_code"),
                    (dict(payload(), device_id="connection-fixture-alice"), "device_id_taken"),
                ]
                for candidate, expected in attempts:
                    with Peer(address) as denied:
                        response = denied.request(T.PHONE_OTP_VERIFY_REQUEST, candidate)
                    assert response["type"] == "error" and response["payload"]["code"] == expected
                    assert app.state._runtime_payload() == before
                    assert not app.state.devices[device].active

            def verify_failed() -> None:
                try:
                    with Peer(address) as peer:
                        responses.append(peer.request(T.PHONE_OTP_VERIFY_REQUEST, payload()))
                except Exception as error:
                    errors.append(type(error).__name__)

            def save_other() -> None:
                try:
                    save_started.set()
                    app.state.save_runtime_state()
                    save_finished.set()
                except Exception as error:
                    errors.append(type(error).__name__)

            with patch.object(app.state, "_write_runtime_state", side_effect=fail_once):
                worker = threading.Thread(target=verify_failed)
                other = threading.Thread(target=save_other) if concurrent else None
                worker.start()
                try:
                    assert entered.wait(5), "Actual phone verification did not reach persistence"
                    if other:
                        other.start()
                        assert save_started.wait(5)
                        assert not save_finished.wait(0.15), "Unrelated save crossed the owned barrier"
                finally:
                    release.set()
                    worker.join(10)
                    if other:
                        other.join(10)
                assert not worker.is_alive() and (not other or not other.is_alive())
            assert not errors, errors
            assert len(responses) == 1
            assert responses[0]["type"] == "error"
            assert responses[0]["payload"]["code"] == "unknown"
            assert app.state._runtime_payload() == before, "Failed sign-in left staged account state"
            assert set(app.state.sessions) == original_sessions
            challenge = app.phone_otp_service._codes.get(PHONE)
            assert challenge and challenge.delivered and challenge.code == code
            assert not concurrent or save_finished.is_set()

            app.state.save_runtime_state()
            restored = ServerApplication(**args, phone_otp_sender=MockSender())
            for name in AUTH_COLLECTIONS:
                assert restored.state._runtime_payload()[name] == before[name]
            with Peer(address) as retry:
                accepted = retry.request(T.PHONE_OTP_VERIFY_REQUEST, payload())
                assert accepted["type"] == "phone_otp_verify_response"
                admitted = accepted["payload"]
                credential = admitted["session_id"]
                current_owner = admitted["user_id"]
                assert not owner or current_owner == owner
                assert app.auth_service.resolve_session(credential).user_id == current_owner
                assert app.state.devices[device].user_id == current_owner
                assert app.state.devices[device].active
                with Peer(address) as inspected:
                    inspected.credential, inspected.actor = credential, current_owner
                    assert inspected.request(T.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"
                if device_before is not None:
                    assert asdict(app.state.devices[device]) == dict(device_before, active=True)
                    assert revoked_session not in app.state.sessions
                    with Peer(address) as denied:
                        denied.credential, denied.actor = revoked_session, current_owner
                        old = denied.request(T.SESSION_INFO_REQUEST, {})
                    assert old["type"] == "error" and old["payload"]["code"] == "invalid_session"
                assert set(app.state.sessions) == original_sessions | {credential}
                denied = retry.request(T.PHONE_OTP_VERIFY_REQUEST, payload())
                assert denied["type"] == "error"
                assert denied["payload"]["code"] == "invalid_otp_code"
            fresh = ServerApplication(**args, phone_otp_sender=MockSender())
            assert fresh.auth_service.resolve_session(credential).user_id == current_owner
            assert fresh.auth_service.session_info(credential)["user_id"] == current_owner
            assert fresh.state.devices[device].active
            if device_before is not None:
                assert asdict(fresh.state.devices[device]) == dict(device_before, active=True)
                assert revoked_session not in fresh.state.sessions
            assert set(fresh.state.sessions) == original_sessions | {credential}
            assert app.auth_service.resolve_session(retained.credential).user_id == "u_alice"
        row = {
            "storage": storage,
            "mode": mode,
            "concurrent_save": concurrent,
            "passed": True,
            "structured_failure": "unknown",
            "exact_memory_rollback": True,
            "failed_auth_not_published": True,
            "valid_challenge_retry": True,
            "success_single_use": True,
            "durable_owner_session": True,
        }
        (evidence / "verification.json").write_text(json.dumps(row, indent=2), encoding="utf-8")
        return row


def verify_denials(storage: str, evidence: Path) -> list[dict]:
    """Negative authentication cannot activate a genuinely revoked device."""
    evidence.mkdir(parents=True, exist_ok=False)
    rows = []
    with tempfile.TemporaryDirectory(prefix="phone-inactive-denials-") as directory:
        args = {
            "state_file" if storage == "json" else "db_file": str(Path(directory) / "service")
        }
        now = [time.time()]
        sender = MockSender()
        app = ServerApplication(**args, phone_otp_sender=sender, clock=lambda: now[0])
        # Keep default rate limits while advancing the owned authentication clock.
        app.rate_limiter = RateLimiter(clock=lambda: now[0])
        device_id = "phone-denied-device"
        with local_server(app) as address, Peer(address) as other_owner:
            other_owner.login("alice")
            old_session, device_before = revoke_phone_device(
                app, address, device_id, clock=lambda: now[0],
            )
            owner = app.state.devices[device_id].user_id
            secret, _ = app.two_fa_service.begin_enable(owner)
            app.two_fa_service.confirm_enable(owner, generate_totp_code(secret, at=now[0]))
            for scenario in ("wrong-code", "missing-factor", "wrong-factor", "foreign-device",
                             "expired", "exhausted", "undelivered"):
                now[0] += 31
                with Peer(address) as requester:
                    response = requester.request(T.PHONE_OTP_REQUEST, {"phone_number": PHONE})
                    assert response["type"] == "phone_otp_request_response", (
                        scenario, response["type"], response.get("payload", {}).get("code", "")
                    )
                    code = sender.latest_for(PHONE).code
                    payload = {"phone_number": PHONE, "code": code, "device_id": device_id,
                               "two_fa_code": generate_totp_code(secret, at=now[0])}
                    before = deepcopy(app.state._runtime_payload())
                    expected = "invalid_otp_code"
                    if scenario == "wrong-code":
                        payload["code"] = "not-a-code"
                    elif scenario == "missing-factor":
                        payload["two_fa_code"] = ""
                        expected = "two_fa_required"
                    elif scenario == "wrong-factor":
                        payload["two_fa_code"] = "not-a-code"
                        expected = "invalid_two_fa_code"
                    elif scenario == "foreign-device":
                        payload["device_id"] = "connection-fixture-alice"
                        expected = "device_id_taken"
                    elif scenario == "expired":
                        now[0] += 301
                        expected = "otp_expired"
                    elif scenario == "exhausted":
                        for attempt in range(MAX_VERIFY_ATTEMPTS):
                            response = requester.request(T.PHONE_OTP_VERIFY_REQUEST,
                                                         dict(payload, code="not-a-code"))
                            error = "invalid_otp_code" if attempt + 1 < MAX_VERIFY_ATTEMPTS else "otp_attempts_exhausted"
                            assert response["type"] == "error" and response["payload"]["code"] == error
                            assert app.state._runtime_payload() == before
                        expected = "otp_attempts_exhausted"
                    elif scenario == "undelivered":
                        # Explicit record fixture: exercise verification before delivery acknowledgement.
                        app.phone_otp_service._codes[PHONE].delivered = False
                    response = requester.request(T.PHONE_OTP_VERIFY_REQUEST, payload)
                    assert response["type"] == "error" and response["payload"]["code"] == expected
                assert app.state._runtime_payload() == before
                assert asdict(app.state.devices[device_id]) == device_before
                assert old_session not in app.state.sessions
                fresh = ServerApplication(**args, phone_otp_sender=MockSender(), clock=lambda: now[0])
                assert asdict(fresh.state.devices[device_id]) == device_before
                assert old_session not in fresh.state.sessions
                rows.append({"storage": storage, "case": scenario, "passed": True,
                             "inactive_preserved": True, "authentication_unchanged": True,
                             "delivery_clock_record_fixture": True})
    (evidence / "verification.json").write_text(json.dumps({"passed": True, "cases": rows}, indent=2))
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="phone-atomic-evidence-") as directory:
        evidence = args.evidence_dir or Path(directory)
        evidence.mkdir(parents=True, exist_ok=True)
        rows = []
        denials = []
        for storage in ("json", "sqlite"):
            for mode in ("new-owner", "existing-owner-new-device", "existing-device", "revoked-device"):
                for concurrent in (False, True):
                    label = mode + ("-concurrent" if concurrent else "-serial")
                    rows.append(verify(storage, mode, concurrent, evidence / storage / label))
            denials.extend(verify_denials(storage, evidence / storage / "inactive-denials"))
        (evidence / "verification.json").write_text(
            json.dumps({"passed": True, "cases": rows, "denials": denials, "external_sms_verified": False}, indent=2),
            encoding="utf-8",
        )
    print("[ok] real TCP phone save rollback/retry and durable authority", len(rows))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
