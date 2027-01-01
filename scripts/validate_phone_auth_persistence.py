"""Real phone authentication rollback/retry over owned TCP and durable stores.

SMS delivery, one failed write and the concurrent-save barrier are explicit
fixtures. No user accounts, external SMS or bearer credentials are printed.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.phone_otp import MockSender
from server.server.services.two_fa import generate_totp_code

PHONE = "+15550000101"
AUTH_COLLECTIONS = ("users", "devices", "sessions")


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
        device = "phone-existing-device" if mode == "existing-device" else "phone-new-device"
        with local_server(app) as address, Peer(address) as retained:
            retained.login("alice")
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
                assert set(app.state.sessions) == original_sessions | {credential}
                denied = retry.request(T.PHONE_OTP_VERIFY_REQUEST, payload())
                assert denied["type"] == "error"
                assert denied["payload"]["code"] == "invalid_otp_code"
            fresh = ServerApplication(**args, phone_otp_sender=MockSender())
            assert fresh.auth_service.resolve_session(credential).user_id == current_owner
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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="phone-atomic-evidence-") as directory:
        evidence = args.evidence_dir or Path(directory)
        evidence.mkdir(parents=True, exist_ok=True)
        rows = []
        for storage in ("json", "sqlite"):
            for mode in ("new-owner", "existing-owner-new-device", "existing-device"):
                for concurrent in (False, True):
                    label = mode + ("-concurrent" if concurrent else "-serial")
                    rows.append(verify(storage, mode, concurrent, evidence / storage / label))
        (evidence / "verification.json").write_text(
            json.dumps({"passed": True, "cases": rows, "external_sms_verified": False}, indent=2),
            encoding="utf-8",
        )
    print("[ok] real TCP phone save rollback/retry and durable authority", len(rows))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
