"""Real Qt-free phone challenge/sign-in SDK against owned durable TCP services.

SMS delivery, response corruption and expiry advancement are explicit fixtures.
No external SMS provider or user account is contacted.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
from dataclasses import asdict
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_phone_auth_persistence import revoke_phone_device
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.phone_otp import DisabledSender, MockSender
from server.server.services.two_fa import generate_totp_code

PHONE = "+15550000101"
MALFORMED = (
    "phone-missing", "phone-type", "phone-other", "length-missing", "length-bool",
    "length-string", "length-zero", "length-negative", "length-large", "expiry-missing",
    "expiry-bool", "expiry-string", "expiry-zero", "expiry-negative", "expiry-large",
    "actor", "actor-type", "session", "session-type", "payload", "response-type",
    "signup-support-type", "signup-support-null",
)
CASES = ("new", "existing", "two-factor", "expired", "unavailable", "delivery-failed", "legacy",
         "signup", "signup-existing", "signup-two-factor", "signup-legacy-server", "signup-disabled", "reactivated", "reactivated-two-factor", *MALFORMED)


def mutate(response: dict, scenario: str) -> dict:
    result = deepcopy(response)
    payload = result["payload"]
    if scenario.startswith("signup-support-"):
        payload["supports_signup"] = "true" if scenario.endswith("type") else None
    elif scenario == "phone-missing":
        payload.pop("phone_number")
    elif scenario == "phone-type":
        payload["phone_number"] = 12
    elif scenario == "phone-other":
        payload["phone_number"] = "+15550000102"
    elif scenario.startswith("length-"):
        values = {"bool": True, "string": "6", "zero": 0, "negative": -1, "large": 33}
        suffix = scenario.removeprefix("length-")
        if suffix == "missing":
            payload.pop("code_length")
        else:
            payload["code_length"] = values[suffix]
    elif scenario.startswith("expiry-"):
        values = {"bool": True, "string": "300", "zero": 0, "negative": -1, "large": 2**63}
        suffix = scenario.removeprefix("expiry-")
        if suffix == "missing":
            payload.pop("expires_in_seconds")
        else:
            payload["expires_in_seconds"] = values[suffix]
    elif scenario in ("actor", "actor-type"):
        result["actor_user_id"] = "u_other" if scenario == "actor" else False
    elif scenario in ("session", "session-type"):
        result["session_id"] = "unrelated-fixture" if scenario == "session" else False
    elif scenario == "payload":
        result["payload"] = []
    elif scenario == "response-type":
        result["type"] = "profile_response"
    return result


class OwnedSender(MockSender):
    def __init__(self, destination: Path, scenario: str, clock: list[float]) -> None:
        super().__init__()
        self.destination = destination
        self.scenario = scenario
        self.clock = clock

    def send(self, phone_number: str, code: str) -> None:
        if self.scenario == "delivery-failed":
            raise ServiceError(ErrorCode.PHONE_OTP_DELIVERY_FAILED)
        super().send(phone_number, code)
        self.destination.write_text(code, encoding="ascii")
        if self.scenario == "expired":
            self.clock[0] += 301


def run_sdk(binary: Path, config: dict, temporary: Path, evidence: Path, label: str) -> None:
    path = temporary / (label + ".json")
    path.write_text(json.dumps(config), encoding="utf-8")
    result = subprocess.run(
        [str(binary), str(path)], cwd=ROOT, text=True, encoding="utf-8", errors="replace",
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=45, check=False,
    )
    (evidence / (label + ".log")).write_text(result.stdout, encoding="utf-8")
    assert result.returncode == 0, (label, result.stdout)


def verify(binary: Path, evidence: Path, storage_kind: str, scenario: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="phone-sdk-") as directory:
        temporary = Path(directory)
        code_path = temporary / "issued-code.txt"
        factor_path = temporary / "second-factor.txt"
        clock = [time.time()]
        sender = DisabledSender() if scenario == "unavailable" else OwnedSender(code_path, scenario, clock)
        storage = {"db_file" if storage_kind == "sqlite" else "state_file": str(temporary / "service")}
        app = ServerApplication(**storage, phone_otp_sender=sender, clock=lambda: clock[0])
        expected_user = ""
        if scenario in ("existing", "two-factor", "signup-existing", "signup-two-factor",
                        "reactivated", "reactivated-two-factor"):
            app.phone_otp_service.request_code(PHONE)
            issued = sender.latest_for(PHONE)
            assert issued is not None
            user, sid, created = app.phone_otp_service.verify_code(
                PHONE, issued.code, device_id="phone-sdk-bootstrap", display_name="Phone SDK owner",
            )
            assert created
            expected_user = user.user_id
            app.auth_service.end_session(sid)
            if scenario in ("two-factor", "signup-two-factor", "reactivated-two-factor"):
                secret, _ = app.two_fa_service.begin_enable(expected_user)
                factor = generate_totp_code(secret, at=clock[0])
                app.two_fa_service.confirm_enable(expected_user, factor)
                factor_path.write_text(factor, encoding="ascii")
            clock[0] += 31
            if scenario in ("two-factor", "signup-two-factor", "reactivated-two-factor"):
                factor_path.write_text(generate_totp_code(secret, at=clock[0]), encoding="ascii")
        revoked_session = ""
        device_before = None
        if scenario in ("reactivated", "reactivated-two-factor"):
            with local_server(app) as bootstrap:
                revoked_session, device_before = revoke_phone_device(
                    app, bootstrap, "phone-sdk-device",
                    two_fa_secret=secret if scenario == "reactivated-two-factor" else None,
                    clock=lambda: clock[0],
                )
        initial_sessions = set(app.state.sessions)
        before = deepcopy(app.state._runtime_payload())
        signup_required = []
        dispatch = app.dispatch

        def controlled_dispatch(message: dict, **kwargs) -> dict:
            response = dispatch(message, **kwargs)
            if response.get("type") == "phone_otp_request_response":
                if scenario in MALFORMED:
                    return mutate(response, scenario)
                if scenario == "signup-legacy-server":
                    response["payload"].pop("supports_signup")
                elif scenario == "signup-disabled":
                    response["payload"]["supports_signup"] = False
            if response.get("payload", {}).get("code") == "phone_signup_required":
                assert app.state._runtime_payload() == before
                signup_required.append(True)
            return response

        app.dispatch = controlled_dispatch
        with local_server(app) as address:
            config = {
                "host": address[0], "port": address[1], "phone": PHONE,
                "device": "phone-sdk-device", "code_path": str(code_path), "user_id": expected_user,
                "signup_capability": "false" if scenario in ("signup-legacy-server", "signup-disabled") else "true",
            }
            if scenario in ("signup", "signup-existing", "signup-two-factor"):
                config["operation"] = "signup"
            if scenario in MALFORMED:
                config["expected_error"] = "bad_response"
            elif scenario == "unavailable":
                config["expected_error"] = "phone_otp_unavailable"
            elif scenario == "delivery-failed":
                config["expected_error"] = "phone_otp_delivery_failed"
            elif scenario == "expired":
                config["verify_error"] = "otp_expired"
            elif scenario == "legacy":
                config["operation"] = "legacy"
            if scenario in ("two-factor", "signup-two-factor", "reactivated-two-factor"):
                config["factor_path"] = str(factor_path)
            run_sdk(binary, config, temporary, evidence, "sdk")
        created_sessions = set(app.state.sessions) - initial_sessions
        authenticated = scenario in ("new", "existing", "two-factor", "signup", "signup-existing",
                                     "signup-two-factor", "signup-legacy-server", "signup-disabled", "reactivated",
                                     "reactivated-two-factor")
        assert bool(signup_required) == (scenario == "signup")
        assert len(created_sessions) == int(authenticated)
        if authenticated:
            session_id, = created_sessions
            session = app.state.sessions[session_id]
            owner = session.user_id
            assert not expected_user or owner == expected_user
            assert session.device_id == "phone-sdk-device"
            assert app.state.devices[session.device_id].user_id == owner
            assert app.state.users[owner].username == "phone:" + PHONE
            names = app.state.users[owner]
            assert (names.first_name, names.last_name) == (("Ada", "Lovelace") if scenario == "signup" else (None, None))
            restarted = ServerApplication(**storage, phone_otp_sender=MockSender(), clock=lambda: clock[0])
            assert restarted.state.sessions[session_id].user_id == owner
            assert restarted.state.devices[session.device_id].user_id == owner
            assert restarted.auth_service.session_info(session_id)["user_id"] == owner
            if device_before is not None:
                assert asdict(app.state.devices[session.device_id]) == dict(device_before, active=True)
                assert asdict(restarted.state.devices[session.device_id]) == dict(device_before, active=True)
                assert revoked_session not in restarted.state.sessions
            with local_server(restarted) as address:
                resume = {"host": address[0], "port": address[1], "operation": "resume",
                          "session_id": session_id, "user_id": owner}
                run_sdk(binary, resume, temporary, evidence, "durable-resume")
                wrong_owner = dict(resume, user_id="u_bob", expected_error="session_actor_mismatch")
                run_sdk(binary, wrong_owner, temporary, evidence, "wrong-owner-resume")
                if revoked_session:
                    with Peer(address) as denied:
                        denied.credential, denied.actor = revoked_session, owner
                        response = denied.request(MessageType.SESSION_INFO_REQUEST, {})
                    assert response["type"] == "error" and response["payload"]["code"] == "invalid_session"
        else:
            assert not created_sessions
        summary = {
            "passed": True, "storage": storage_kind, "scenario": scenario,
            "authenticated": authenticated, "new_sessions": len(created_sessions),
            "delivery": "fixture-only; no external SMS", "real_path": "Qt-free Core/TCP/Python/authority/durable data",
        }
        (evidence / "verification.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
        return summary


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--case", choices=CASES, action="append")
    args = parser.parse_args()
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    unit = subprocess.run([str(binary)], text=True, capture_output=True, timeout=30, check=False)
    (evidence / "unit.log").write_text(unit.stdout + unit.stderr, encoding="utf-8")
    assert unit.returncode == 0
    cases = [verify(binary, evidence / storage / scenario, storage, scenario)
             for storage in ("json", "sqlite") for scenario in args.case or CASES]
    (evidence / "verification.json").write_text(json.dumps({
        "passed": True, "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "cases": cases, "external_sms_verified": False,
    }, indent=2), encoding="utf-8")
    print("[ok] real phone SDK metadata/auth/authority and durable cases", len(cases))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
