"""Exercise email password recovery, revocation and persistence over local TCP."""
from __future__ import annotations

import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_phone_otp import FakeClock
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.redis_cache import FakeRedisTransport, RedisCacheBridge
from server.server.services.two_fa import generate_totp_code


def check_reset(**storage):
    inbox = {}
    reset_inbox = {}
    clock = FakeClock()
    cache = RedisCacheBridge(FakeRedisTransport())
    app = ServerApplication(clock=clock, redis_cache=cache, email_sender=inbox.__setitem__,
                            password_reset_sender=reset_inbox.__setitem__, **storage)
    email = "recover@example.test"
    original = "original-fixture-password"
    replacement = "replacement-fixture-password"
    send_code = MessageType.EMAIL_PASSWORD_RESET_CODE_REQUEST
    reset = MessageType.EMAIL_PASSWORD_RESET_REQUEST
    with local_server(app) as address, Peer(address) as session, Peer(address) as recovery, Peer(address) as bob:
        assert session.request(MessageType.EMAIL_REGISTRATION_CODE_REQUEST, {"email": email})["type"] == (
            "email_registration_code_response"
        )
        register = session.request(MessageType.REGISTER_REQUEST, {
            "username": email, "password": original, "display_name": "Recover", "device_id": "reset-fixture",
            "email_code": inbox[email],
        })
        assert register["type"] == "register_response"
        session.credential = register["payload"]["session_id"]
        session.actor = register["payload"]["user_id"]
        secret, _ = app.two_fa_service.begin_enable(session.actor)
        factor = generate_totp_code(secret, at=clock())
        app.two_fa_service.confirm_enable(session.actor, factor)
        bob.login("bob")
        assert session.request(MessageType.CONVERSATION_SYNC, {})["type"] == "conversation_sync"

        request = {"email": email.upper(), "new_password": replacement, "email_code": inbox[email]}
        assert recovery.request(reset, request)["payload"]["code"] == "invalid_email_code"
        assert recovery.request(send_code, {"email": email.upper()})["type"] == "email_password_reset_code_response"
        assert recovery.request(send_code, {"email": "absent@example.test"})["type"] == "email_password_reset_code_response"
        assert recovery.request(reset, {**request, "email": "absent@example.test",
                                        "email_code": reset_inbox["absent@example.test"]})["payload"]["code"] == "invalid_email_code"
        request["email_code"] = reset_inbox[email]
        assert recovery.request(reset, request)["payload"]["code"] == "two_fa_required"
        assert recovery.request(reset, {**request, "two_fa_code": "wrong"})["payload"]["code"] == "invalid_two_fa_code"
        assert session.request(MessageType.CONVERSATION_SYNC, {})["type"] == "conversation_sync"
        request["two_fa_code"] = factor
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            assert recovery.request(reset, request)["type"] == "error"
        assert session.request(MessageType.CONVERSATION_SYNC, {})["type"] == "conversation_sync"
        assert cache.get_session(session.credential)
        assert session.credential in app.connection_registry.active_sessions()
        response = recovery.request(reset, request)
        assert response["type"] == "email_password_reset_response"
        assert response["payload"]["revoked_sessions"] == 1
        assert not cache.get_session(session.credential)
        assert session.credential not in app.connection_registry.active_sessions()
        assert session.request(MessageType.CONVERSATION_SYNC, {})["payload"]["code"] == "invalid_session"
        ended, = [event for event in session.pending if event["type"] == "session_ended"]
        assert ended["session_id"] == session.credential and ended["actor_user_id"] == session.actor
        assert ended["payload"] == {"reason": "password_reset"}
        assert bob.request(MessageType.CONVERSATION_SYNC, {})["type"] == "conversation_sync"
        assert not any(event["type"] == "session_ended" for event in bob.pending)
        assert recovery.request(reset, request)["payload"]["code"] == "invalid_email_code"

    restored = ServerApplication(clock=clock, **storage)
    with local_server(restored) as address, Peer(address) as login:
        args = {"username": email, "password": original, "device_id": "reset-fixture", "two_fa_code": factor}
        assert login.request(MessageType.LOGIN_REQUEST, args)["payload"]["code"] == "invalid_credentials"
        new = login.request(MessageType.LOGIN_REQUEST, {**args, "password": replacement})
        assert new["type"] == "login_response" and new["payload"]["user_id"] == session.actor
        assert login.request(MessageType.CONVERSATION_SYNC, {}, credential=session.credential,
                             actor=session.actor)["payload"]["code"] == "invalid_session"


if __name__ == "__main__":
    with TemporaryDirectory(prefix="email-password-reset-") as directory:
        check_reset(state_file=str(Path(directory) / "state.json"))
        check_reset(db_file=str(Path(directory) / "state.sqlite3"))
    print("[ok] password recovery verifies email and 2FA, revokes live sessions and survives reload")
