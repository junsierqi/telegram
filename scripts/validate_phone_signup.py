"""Real phone signup before durable account creation over owned TCP stores.

SMS delivery, clock, failed writes and concurrent-save barriers are explicit
fixtures. No external SMS, real user data or bearer credentials are printed.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts import validate_phone_auth_persistence as atomic
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.phone_otp import MockSender
from server.server.services.two_fa import generate_totp_code


def expect_error(response: dict, code: str) -> None:
    assert response["type"] == "error", "Expected a structured phone signup error"
    assert response["payload"]["code"] == code
    assert not response["session_id"] and not response["actor_user_id"]


def verify_signup(storage: str, evidence: Path) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="phone-signup-") as directory:
        args = {"state_file" if storage == "json" else "db_file": str(Path(directory) / "service")}
        sender = MockSender()
        offset = [0.0]
        clock = lambda: time.time() + offset[0]
        app = ServerApplication(**args, phone_otp_sender=sender, clock=clock)
        rows = []
        with local_server(app) as address, Peer(address) as peer:
            def challenge(phone: str) -> str:
                response = peer.request(T.PHONE_OTP_REQUEST, {"phone_number": phone})
                assert response["type"] == "phone_otp_request_response"
                assert response["payload"]["supports_signup"] is True
                return sender.latest_for(phone).code

            for index, (first, last) in enumerate((("Ada", "Lovelace"), ("Single", ""), ("\U0001f642" * 64, "\U0001f680" * 64))):
                phone = "+155500002" + str(index).zfill(2)
                code = challenge(phone)
                before = deepcopy(app.state._runtime_payload())
                payload = {"phone_number": phone, "code": code, "device_id": "signup-" + str(index), "require_signup": True}
                wrong = dict(payload, code=("0" if code[0] != "0" else "1") + code[1:])
                expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, wrong), "invalid_otp_code")
                expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, payload), "phone_signup_required")
                assert app.state._runtime_payload() == before, "Opening signup created account state"
                assert app.phone_otp_service._codes[phone].code == code
                app.state.save_runtime_state()
                fresh = ServerApplication(**args, phone_otp_sender=MockSender())
                for name in ("users", "devices", "sessions"):
                    assert fresh.state._runtime_payload()[name] == before[name]
                # Finish on another real connection, not a connection-local fake account.
                with Peer(address) as finisher:
                    accepted = finisher.request(T.PHONE_OTP_VERIFY_REQUEST, dict(payload, first_name=first, last_name=last))
                assert accepted["type"] == "phone_otp_verify_response"
                result = accepted["payload"]
                assert result["new_account"] is True
                user = app.state.users[result["user_id"]]
                assert (user.first_name, user.last_name) == (first, last)
                assert user.public_display_name == first + (" " + last if last else "")
                assert user.public_username == "" and phone not in user.public_user_id
                expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, dict(payload, first_name=first, last_name=last)), "invalid_otp_code")
                fresh = ServerApplication(**args, phone_otp_sender=MockSender())
                restored = fresh.state.users[user.user_id]
                assert (restored.first_name, restored.last_name) == (first, last)
                assert fresh.auth_service.resolve_session(result["session_id"]).user_id == user.user_id
                with local_server(fresh) as restarted, Peer(restarted) as restored_peer:
                    restored_peer.credential, restored_peer.actor = result["session_id"], user.user_id
                    profile = restored_peer.request(T.PROFILE_GET_REQUEST, {})
                    assert profile["type"] == "profile_response"
                    assert profile["payload"]["first_name"] == first
                    assert profile["payload"]["last_name"] == last
                rows.append({"case": "named-owner-" + str(index), "passed": True, "pre_finish_no_identity": True, "cross_connection_finish": True, "durable_parts": True})

            invalid = (
                {"require_signup": "true"}, {"require_signup": 1},
                {"first_name": "", "last_name": ""}, {"first_name": "A" * 65, "last_name": ""},
                {"first_name": "Ada", "last_name": "B" * 65}, {"first_name": " Ada", "last_name": ""},
                {"first_name": "A\nB", "last_name": ""}, {"first_name": False, "last_name": ""},
                {"first_name": "Ada"}, {"last_name": "Name"},
                {"require_signup": False, "first_name": "Ada", "last_name": ""},
            )
            for index, fields in enumerate(invalid):
                phone = "+155500003" + str(index).zfill(2)
                code = challenge(phone)
                before = deepcopy(app.state._runtime_payload())
                payload = {"phone_number": phone, "code": code, "device_id": "bad-signup-" + str(index), "require_signup": True, **fields}
                expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, payload), "invalid_registration_payload")
                assert app.state._runtime_payload() == before
                assert app.phone_otp_service._codes[phone].code == code
            rows.append({"case": "malformed-input", "passed": True, "invalid_cases": len(invalid)})

            phone = "+15550000401"
            code = challenge(phone)
            legacy = {"phone_number": phone, "code": code, "device_id": "legacy-signup", "display_name": "Legacy owner"}
            accepted = peer.request(T.PHONE_OTP_VERIFY_REQUEST, legacy)
            assert accepted["type"] == "phone_otp_verify_response"
            owner = app.state.users[accepted["payload"]["user_id"]]
            assert owner.display_name == "Legacy owner" and owner.first_name is None and owner.last_name is None
            offset[0] += 31
            secret, _ = app.two_fa_service.begin_enable(owner.user_id)
            app.two_fa_service.confirm_enable(owner.user_id, generate_totp_code(secret, at=clock()))
            code = challenge(phone)
            existing = dict(legacy, code=code, require_signup=True, first_name="Do not", last_name="overwrite")
            expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, existing), "two_fa_required")
            response = peer.request(T.PHONE_OTP_VERIFY_REQUEST, dict(existing, two_fa_code=generate_totp_code(secret, at=clock())))
            assert response["type"] == "phone_otp_verify_response" and response["payload"]["new_account"] is False
            assert owner.display_name == "Legacy owner" and owner.first_name is None and owner.last_name is None
            rows.append({"case": "legacy-and-existing-factor", "passed": True, "existing_names_unchanged": True})

            phone = "+15550000402"
            code = challenge(phone)
            before = deepcopy(app.state._runtime_payload())
            payload = {"phone_number": phone, "code": code, "device_id": "expired-signup", "require_signup": True}
            expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, payload), "phone_signup_required")
            offset[0] += 301
            expect_error(peer.request(T.PHONE_OTP_VERIFY_REQUEST, dict(payload, first_name="Expired", last_name="")), "otp_expired")
            assert app.state._runtime_payload() == before
            rows.append({"case": "expired-before-finish", "passed": True})
        proof = {"passed": True, "storage": storage, "rows": rows, "external_sms_verified": False}
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
        return proof


def verify_atomic_signup(storage: str, concurrent: bool, evidence: Path) -> dict:
    # Run the original real-TCP failure/concurrency oracle without replacing any
    # assertion; only add the new optional wire fields to its owned requests.
    request = Peer.request
    applications = []

    def create(*args, **kwargs):
        app = ServerApplication(*args, **kwargs)
        applications.append(app)
        return app

    def signup_request(peer, kind, payload, **kwargs):
        if kind == T.PHONE_OTP_VERIFY_REQUEST:
            payload = dict(payload, require_signup=True, first_name="Atomic", last_name="Signup")
        return request(peer, kind, payload, **kwargs)

    with patch.object(Peer, "request", signup_request), patch.object(atomic, "ServerApplication", side_effect=create):
        row = atomic.verify(storage, "new-owner", concurrent, evidence)
    assert applications
    found = [user for app in applications for user in app.state.users.values() if user.username == "phone:" + atomic.PHONE]
    assert found and all((user.first_name, user.last_name) == ("Atomic", "Signup") for user in found)
    return {**row, "named_signup_payload_fixture": True, "canonical_parts_checked": True}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="phone-signup-evidence-") as directory:
        evidence = args.evidence_dir or Path(directory)
        evidence.mkdir(parents=True, exist_ok=True)
        rows = []
        for storage in ("json", "sqlite"):
            rows.append(verify_signup(storage, evidence / storage / "signup"))
            for concurrent in (False, True):
                rows.append(verify_atomic_signup(storage, concurrent, evidence / storage / ("concurrent" if concurrent else "serial")))
        (evidence / "verification.json").write_text(json.dumps({"passed": True, "rows": rows, "validation_type": "real-product-path", "sms_and_fault_fixtures": True}, indent=2), encoding="utf-8")
    print("[ok] real TCP canonical phone signup, precreation boundary, legacy and atomic retry", len(rows))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
