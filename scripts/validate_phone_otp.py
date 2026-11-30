"""Validator for phone-number + OTP authentication (M90).

Drives an in-process ServerApplication through the request/verify flow with
the default MockSender so we can pluck the issued code from its outbox
instead of intercepting SMS.

Scenarios:
  1. request_code -> response with code_length=6 + ttl + MockSender records
     a (phone, code) entry.
  2. verify_code with the correct code -> session minted; user_id stable
     per phone; new_account=True the first time, False the second.
  3. Bad phone format -> INVALID_PHONE_NUMBER (e.g. missing leading +).
  4. verify_code with wrong code -> INVALID_OTP_CODE; after 5 wrong
     attempts -> OTP_ATTEMPTS_EXHAUSTED.
  5. request_code resend within 30s cooldown -> PHONE_OTP_RATE_LIMITED.
  6. expired code -> OTP_EXPIRED (drives the FakeClock past TTL).
  7. phone sessions authorize sync and enforce authenticator and device ownership.
  8. real-provider HTTP request contract and unavailable/failed delivery handling.
  9. new public identities and directory queries omit verified phone numbers.
  10. phone identity, device, session and authenticator survive durable reload.
"""
from __future__ import annotations

import sys
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import MagicMock
from urllib.error import HTTPError
from urllib.parse import parse_qs

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from server.server.state import UserRecord  # noqa: E402
from server.server.services.phone_otp import MockSender, configured_sender  # noqa: E402
from server.server.services.two_fa import generate_totp_code  # noqa: E402


class FakeClock:
    def __init__(self, start: float = 1_000_000.0) -> None:
        self.t = start

    def __call__(self) -> float:
        return self.t

    def advance(self, delta: float) -> None:
        self.t += delta


def _request(app, phone, seq):
    return app.dispatch({
        **make_envelope(MessageType.PHONE_OTP_REQUEST, correlation_id=f"corr_otpr_{seq}", sequence=seq),
        "payload": {"phone_number": phone},
    })


def _verify(app, phone, code, device, display_name, seq, *, factor=""):
    return app.dispatch({
        **make_envelope(MessageType.PHONE_OTP_VERIFY_REQUEST, correlation_id=f"corr_otpv_{seq}", sequence=seq),
        "payload": {
            "phone_number": phone,
            "code": code,
            "device_id": device,
            "display_name": display_name,
            "two_fa_code": factor,
        },
    })


def scenario_request_then_verify_creates_account():
    print("[scenario] request -> verify -> session + new account")
    clock = FakeClock()
    app = ServerApplication(clock=clock)
    resp = _request(app, "+15551234567", 1)
    assert resp["type"] == "phone_otp_request_response", resp
    assert resp["payload"]["code_length"] == 6
    assert resp["payload"]["expires_in_seconds"] >= 60
    sender = app.phone_otp_service.sender
    code = sender.latest_for("+15551234567").code
    verify = _verify(app, "+15551234567", code, "dev_phone_a", "Carol", 2)
    assert verify["type"] == "phone_otp_verify_response", verify
    payload = verify["payload"]
    assert payload["new_account"] is True
    assert payload["display_name"] == "Carol"
    assert payload["session_id"] in app.state.sessions
    user_id = payload["user_id"]
    assert user_id.startswith("u_phone_") and "15551234567" not in user_id
    # Second pass: same phone, no new account.
    clock.advance(60.0)
    _request(app, "+15551234567", 3)
    code2 = sender.latest_for("+15551234567").code
    verify2 = _verify(app, "+15551234567", code2, "dev_phone_a", "Carol Renamed", 4)
    assert verify2["payload"]["new_account"] is False
    assert verify2["payload"]["user_id"] == user_id
    print("[ok ] OTP request + verify round-trip")


def scenario_invalid_phone_number():
    print("[scenario] non-E.164 phone -> INVALID_PHONE_NUMBER")
    app = ServerApplication()
    for bad in ["", "5551234567", "+abc1234567", "+1"]:
        resp = _request(app, bad, 1)
        assert resp["type"] == "error", resp
        assert resp["payload"]["code"] == "invalid_phone_number", resp
    print("[ok ] bad phone numbers rejected")


def scenario_wrong_code_then_attempts_exhausted():
    print("[scenario] wrong code 5x -> OTP_ATTEMPTS_EXHAUSTED")
    app = ServerApplication()
    _request(app, "+15551234567", 1)
    real = app.phone_otp_service.sender.latest_for("+15551234567").code
    wrong = "000000" if real != "000000" else "000001"
    for i in range(4):
        resp = _verify(app, "+15551234567", wrong, "dev_x", "", 2 + i)
        assert resp["type"] == "error", resp
        assert resp["payload"]["code"] == "invalid_otp_code", resp
    last = _verify(app, "+15551234567", wrong, "dev_x", "", 6)
    assert last["payload"]["code"] == "otp_attempts_exhausted", last
    # Even with the right code, attempts are exhausted now.
    after = _verify(app, "+15551234567", real, "dev_x", "", 7)
    assert after["payload"]["code"] == "otp_attempts_exhausted", after
    print("[ok ] attempts cap fires + locks subsequent verifies")


def scenario_resend_cooldown():
    print("[scenario] re-request within 30s cooldown -> PHONE_OTP_RATE_LIMITED")
    clock = FakeClock()
    app = ServerApplication(clock=clock)
    _request(app, "+15551234567", 1)
    resp = _request(app, "+15551234567", 2)
    assert resp["type"] == "error", resp
    assert resp["payload"]["code"] == "phone_otp_rate_limited", resp
    # After cooldown elapses, request succeeds.
    clock.advance(31.0)
    ok = _request(app, "+15551234567", 3)
    assert ok["type"] == "phone_otp_request_response", ok
    print("[ok ] cooldown enforced + lifts after 30s")


def scenario_expired_code():
    print("[scenario] verify after TTL -> OTP_EXPIRED")
    clock = FakeClock()
    app = ServerApplication(clock=clock)
    _request(app, "+15551234567", 1)
    code = app.phone_otp_service.sender.latest_for("+15551234567").code
    clock.advance(301.0)  # past TTL
    resp = _verify(app, "+15551234567", code, "dev_x", "", 2)
    assert resp["type"] == "error", resp
    assert resp["payload"]["code"] == "otp_expired", resp
    print("[ok ] expired code rejected")


def scenario_session_and_authenticator():
    print("[scenario] phone login issues normal sessions and respects authenticator enrollment")
    clock = FakeClock()
    app = ServerApplication(clock=clock)
    phone = "+15551234567"
    _request(app, phone, 1)
    sms = app.phone_otp_service.sender.latest_for(phone).code
    claimed_device = app.state.devices["dev_alice_win"]
    conflict = _verify(app, phone, sms, claimed_device.device_id, "", 2)
    assert conflict["payload"]["code"] == "device_id_taken", conflict
    assert app.state.devices[claimed_device.device_id] is claimed_device

    first = _verify(app, phone, sms, "", "", 3)["payload"]
    session = app.state.sessions[first["session_id"]]
    assert first["device_id"] == session.device_id
    assert app.state.devices[session.device_id].user_id == first["user_id"]

    user = app.state.users[first["user_id"]]
    user.two_fa_secret = "JBSWY3DPEHPK3PXP"
    clock.advance(61)
    _request(app, phone, 4)
    sms = app.phone_otp_service.sender.latest_for(phone).code
    sessions = set(app.state.sessions)
    devices = set(app.state.devices)
    missing = _verify(app, phone, sms, "dev_phone_factor", "", 5)
    assert missing["payload"]["code"] == "two_fa_required", missing
    wrong = _verify(app, phone, sms, "dev_phone_factor", "", 6, factor="invalid")
    assert wrong["payload"]["code"] == "invalid_two_fa_code", wrong
    assert set(app.state.sessions) == sessions
    assert set(app.state.devices) == devices

    valid_code = generate_totp_code(user.two_fa_secret, at=clock())
    final = _verify(app, phone, sms, "dev_phone_factor", "", 7, factor=valid_code)
    assert final["type"] == "phone_otp_verify_response", final
    for index, payload in enumerate([first, final["payload"]], start=8):
        synced = app.dispatch({
            **make_envelope(MessageType.CONVERSATION_SYNC, correlation_id=f"sync_{index}",
                            sequence=index, session_id=payload["session_id"],
                            actor_user_id=payload["user_id"]),
            "payload": {},
        })
        assert synced["type"] == "conversation_sync", synced
        assert synced["payload"]["conversations"] == []
    print("[ok ] issued phone sessions can sync, and rejected factors create no credentials")


def scenario_delivery_provider():
    print("[scenario] SMS routing and delivery failure")
    phone = "+15551234567"
    disabled = ServerApplication(seed_defaults=False)
    for result in (_request(disabled, phone, 1), _verify(disabled, phone, "123456", "", "", 2)):
        assert result["payload"]["code"] == "phone_otp_unavailable", result
    assert configured_sender({}).name == "disabled"
    for env in ({"TELEGRAM_SMS_PROVIDER": "mock"}, {"TELEGRAM_SMS_PROVIDER": "twilio"}):
        try:
            configured_sender(env)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid SMS provider configuration was accepted")

    clock = FakeClock()
    sender = configured_sender({
        "TELEGRAM_SMS_PROVIDER": "twilio",
        "TELEGRAM_SMS_ACCOUNT_SID": "AC" + "0" * 32,
        "TELEGRAM_SMS_AUTH_TOKEN": "fixture",
        "TELEGRAM_SMS_FROM_NUMBER": "+15550000000",
    })
    sender._opener = MagicMock()
    opener = sender._opener
    opener.open.side_effect = HTTPError("https://api.twilio.com", 503, "unavailable", {}, BytesIO())
    app = ServerApplication(clock=clock, seed_defaults=False, phone_otp_sender=sender)
    failed = _request(app, phone, 3)
    assert failed["payload"]["code"] == "phone_otp_delivery_failed", failed
    request = opener.open.call_args.args[0]
    assert request.full_url == "https://api.twilio.com/2010-04-01/Accounts/AC" + "0" * 32 + "/Messages.json"
    assert request.get_method() == "POST"
    assert request.get_header("Authorization").startswith("Basic ")
    assert opener.open.call_args.kwargs == {"timeout": 5}
    params = parse_qs(request.data.decode("ascii"))
    assert params["From"] == ["+15550000000"] and params["To"] == [phone]
    assert params["ValidityPeriod"] == ["300"]
    failed_code = params["Body"][0].split()[-1].strip(".")
    refused = _verify(app, phone, failed_code, "", "", 4)
    assert refused["payload"]["code"] == "invalid_otp_code", refused
    assert not app.state.users and not app.state.sessions and not app.state.devices
    assert _request(app, phone, 5)["payload"]["code"] == "phone_otp_rate_limited"

    clock.advance(31)
    opener.open.side_effect = None
    opener.open.return_value.__enter__.return_value.status = 201
    assert _request(app, phone, 6)["type"] == "phone_otp_request_response"
    sent_params = parse_qs(opener.open.call_args.args[0].data.decode("ascii"))
    code = sent_params["Body"][0].split()[-1].strip(".")
    assert len(code) == 6 and code.isdecimal()
    assert _verify(app, phone, code, "", "", 7)["type"] == "phone_otp_verify_response"
    print("[ok ] disabled and failed deliveries issue no session; accepted delivery can sign in")


def scenario_phone_identity_privacy():
    print("[scenario] phone numbers stay out of new public identities and directory queries")
    app = ServerApplication(clock=FakeClock())
    bob = app.auth_service.login("bob", "bob_pw", "privacy-bob")
    phone = "+15551234567"
    _request(app, phone, 1)
    signup = _verify(app, phone, app.phone_otp_service.sender.latest_for(phone).code, "", "", 2)["payload"]
    assert signup["display_name"] == "New user"
    assert phone[1:] not in signup["user_id"]

    legacy_phone = "+15551230000"
    legacy_id = "u_phone_" + legacy_phone[1:]
    app.state.users[legacy_id] = UserRecord(legacy_id, f"phone:{legacy_phone}", "", legacy_phone)

    def request(kind, payload, account, sequence):
        return app.dispatch({
            **make_envelope(kind, correlation_id=f"privacy_{sequence}", sequence=sequence,
                            session_id=account["session_id"], actor_user_id=account["user_id"]),
            "payload": payload,
        })

    for number in (phone, legacy_phone):
        results = request(MessageType.USER_SEARCH_REQUEST, {"query": number[1:]}, bob, 3)
        assert results["type"] == "user_search_response"
        assert not results["payload"]["results"]

    results = request(MessageType.USER_SEARCH_REQUEST, {"query": "new user"}, bob, 4)
    assert {row["user_id"] for row in results["payload"]["results"]} == {signup["user_id"]}
    results = request(MessageType.USER_SEARCH_REQUEST, {"query": signup["user_id"]}, bob, 5)
    row, = results["payload"]["results"]
    assert row["user_id"] == signup["user_id"] and row["username"] == ""
    own_profile = request(MessageType.PROFILE_GET_REQUEST, {}, signup, 6)
    assert own_profile["payload"]["username"] == ""

    for peer in (signup["user_id"], legacy_id):
        app.contacts_service.add(owner_user_id=bob["user_id"], target_user_id=peer)
        name, handle, text = app.contacts_service.share(owner_user_id=bob["user_id"], target_user_id=peer)
        assert (name, handle, text) == ("New user", "", "New user")

    _request(app, legacy_phone, 7)
    legacy = _verify(app, legacy_phone, app.phone_otp_service.sender.latest_for(legacy_phone).code, "", "", 8)["payload"]
    assert legacy["user_id"] == legacy_id and not legacy["new_account"]
    assert legacy["display_name"] == "New user"
    print("[ok ] new identities omit the verified number; legacy accounts can still sign in")


def check_phone_restart(**storage):
    clock = FakeClock()
    phone = "+15551234567"
    app = ServerApplication(clock=clock, seed_defaults=False, phone_otp_sender=MockSender(), **storage)
    assert _request(app, phone, 1)["type"] == "phone_otp_request_response"
    first = _verify(app, phone, app.phone_otp_service.sender.latest_for(phone).code, "", "Casey", 2)["payload"]
    assert first["new_account"]
    secret, _ = app.two_fa_service.begin_enable(first["user_id"])
    app.two_fa_service.confirm_enable(first["user_id"], generate_totp_code(secret, at=clock()))

    restored = ServerApplication(clock=clock, seed_defaults=False, phone_otp_sender=MockSender(), **storage)
    session = restored.auth_service.resolve_session(first["session_id"])
    assert session.user_id == first["user_id"]
    assert session.device_id == first["device_id"]
    assert restored.state.users[session.user_id].public_display_name == "Casey"
    assert _request(restored, phone, 3)["type"] == "phone_otp_request_response"
    sms = restored.phone_otp_service.sender.latest_for(phone).code
    missing = _verify(restored, phone, sms, session.device_id, "", 4)
    assert missing["payload"]["code"] == "two_fa_required"
    factor = generate_totp_code(secret, at=clock())
    second = _verify(restored, phone, sms, session.device_id, "", 5, factor=factor)["payload"]
    assert not second["new_account"]
    assert (second["user_id"], second["device_id"]) == (first["user_id"], first["device_id"])
    assert second["session_id"] != first["session_id"]
    assert len(restored.state.users) == len(restored.state.devices) == 1


def scenario_account_after_restart():
    print("[scenario] phone account identity and authenticator are stable after reload")
    with TemporaryDirectory(prefix="phone-auth-reload-") as directory:
        check_phone_restart(state_file=str(Path(directory) / "state.json"))
        check_phone_restart(db_file=str(Path(directory) / "state.sqlite3"))
    print("[ok ] real JSON and SQLite reload keep phone identity, device, session and authenticator")


def main() -> int:
    scenarios = [
        scenario_request_then_verify_creates_account,
        scenario_invalid_phone_number,
        scenario_wrong_code_then_attempts_exhausted,
        scenario_resend_cooldown,
        scenario_expired_code,
        scenario_session_and_authenticator,
        scenario_delivery_provider,
        scenario_phone_identity_privacy,
        scenario_account_after_restart,
    ]
    for s in scenarios:
        s()
    print(f"\nAll {len(scenarios)}/{len(scenarios)} scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
