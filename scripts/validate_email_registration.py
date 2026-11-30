"""Exercise verified email accounts through the real Python dispatcher."""
from __future__ import annotations

import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from server.server.app import ServerApplication
from server.server.protocol import MessageType, ServiceError, make_envelope
from server.server.services.email_registration import configured_email_sender
from server.server.services.two_fa import generate_totp_code
from scripts.validate_phone_otp import FakeClock


def dispatch(app, kind, payload, account=None):
    return app.dispatch({
        **make_envelope(kind, correlation_id="email-fixture", sequence=1,
                        session_id=account["session_id"] if account else "",
                        actor_user_id=account["user_id"] if account else ""),
        "payload": payload,
    })


def check_registration(**storage):
    messages = {}
    clock = FakeClock()
    email = "casey+project@example.test"
    password = "example-fixture-password"
    app = ServerApplication(email_sender=messages.__setitem__, clock=clock, **storage)

    def send(kind, payload, account=None):
        return dispatch(app, kind, payload, account)

    request = MessageType.EMAIL_REGISTRATION_CODE_REQUEST
    register = MessageType.REGISTER_REQUEST
    login = MessageType.LOGIN_REQUEST
    code_args = {"email": "  " + email.upper() + "  "}
    account_args = {"username": email.upper(), "password": password, "display_name": "Casey", "device_id": "email-fixture"}
    assert send(register, account_args)["payload"]["code"] == "invalid_email_code"
    assert send(request, {"email": "not-email"})["payload"]["code"] == "invalid_email_address"
    assert send(request, code_args)["type"] == "email_registration_code_response"
    assert list(messages) == [email]
    assert send(request, {"email": email})["payload"]["code"] == "rate_limited"
    code = messages[email]
    assert send(register, {**account_args, "email_code": "invalid"})["payload"]["code"] == "invalid_email_code"
    assert not any(user.email for user in app.state.users.values())
    response = send(register, {**account_args, "email_code": code})
    assert response["type"] == "register_response", response["type"]
    identity = response["payload"]
    assert email not in repr(identity)
    assert send(register, {**account_args, "email_code": code})["payload"]["code"] == "invalid_email_code"

    bob = send(login, {"username": "bob", "password": "bob_pw", "device_id": "email-search-fixture"})["payload"]
    assert not send(MessageType.USER_SEARCH_REQUEST, {"query": email}, bob)["payload"]["results"]
    result, = send(MessageType.USER_SEARCH_REQUEST, {"query": "Casey"}, bob)["payload"]["results"]
    assert result["username"] == "" and result["user_id"] == identity["user_id"]
    assert app.account_lifecycle_service.export(identity["user_id"])["profile"]["email"] == email

    secret, _ = app.two_fa_service.begin_enable(identity["user_id"])
    factor = generate_totp_code(secret, at=clock())
    app.two_fa_service.confirm_enable(identity["user_id"], factor)
    if storage:
        app = ServerApplication(clock=clock, **storage)
    credentials = {"username": email.upper(), "password": password, "device_id": "email-fixture"}
    assert send(login, credentials)["payload"]["code"] == "two_fa_required"
    signed_in = send(login, {**credentials, "two_fa_code": factor})
    assert signed_in["type"] == "login_response"
    assert signed_in["payload"]["user_id"] == identity["user_id"]
    assert send(MessageType.CONVERSATION_SYNC, {}, signed_in["payload"])["type"] == "conversation_sync"


def check_delivery():
    clock = FakeClock()
    app = ServerApplication(clock=clock)
    request = {
        **make_envelope(MessageType.EMAIL_REGISTRATION_CODE_REQUEST, correlation_id="delivery", sequence=1),
        "payload": {"email": "fixture@example.test"},
    }
    assert app.dispatch(request)["payload"]["code"] == "email_registration_unavailable"
    with patch.dict("os.environ", {
        "TELEGRAM_EMAIL_SMTP_HOST": "smtp.example.test",
        "TELEGRAM_EMAIL_SMTP_FROM": "sender@example.test",
        "TELEGRAM_EMAIL_SMTP_PORT": "465",
        "TELEGRAM_EMAIL_SMTP_USER": "fixture",
        "TELEGRAM_EMAIL_SMTP_PASSWORD": "fixture-only",
    }, clear=True):
        sender = configured_email_sender()
    with patch("server.server.services.email_registration.smtplib.SMTP_SSL") as smtp:
        instance = smtp.return_value.__enter__.return_value
        sender("fixture@example.test", "100001")
        assert smtp.call_args.args == ("smtp.example.test", 465)
        assert smtp.call_args.kwargs["context"].check_hostname
        instance.login.assert_called_once_with("fixture", "fixture-only")
        message = instance.send_message.call_args.args[0]
        assert message["To"] == "fixture@example.test" and "100001" in message.get_content()
        instance.send_message.side_effect = TimeoutError
        try:
            sender("fixture@example.test", "100001")
        except ServiceError as error:
            assert error.code.value == "email_delivery_failed"
        else:
            raise AssertionError("SMTP error was not propagated to registration")


def check_registration_transaction():
    messages = {}
    app = ServerApplication(email_sender=messages.__setitem__, seed_defaults=False)
    email = "retry@example.test"
    request = dispatch(app, MessageType.EMAIL_REGISTRATION_CODE_REQUEST, {"email": email})
    assert request["type"] == "email_registration_code_response"
    args = {"username": email, "password": "fixture-password", "display_name": "Retry",
            "email_code": messages[email]}

    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
        refused = dispatch(app, MessageType.REGISTER_REQUEST, {**args, "device_id": "failed"})
        assert refused["type"] == "error"
        assert not app.state.users and not app.state.devices and not app.state.sessions

    def complete(device):
        return dispatch(app, MessageType.REGISTER_REQUEST, {**args, "device_id": device})

    with ThreadPoolExecutor(max_workers=2) as pool:
        replies = list(pool.map(complete, ["first", "second"]))
    assert {response["type"] for response in replies} == {"register_response", "error"}
    assert next(response for response in replies if response["type"] == "error")["payload"]["code"] == "invalid_email_code"
    assert len(app.state.users) == len(app.state.devices) == len(app.state.sessions) == 1


def check_existing_account_email_update(**storage):
    mailbox = {}
    reset_mailbox = {}
    clock = FakeClock()
    app = ServerApplication(clock=clock, email_update_sender=mailbox.__setitem__,
                            password_reset_sender=reset_mailbox.__setitem__, **storage)
    address = "bind@example.test"
    updated_address = "updated@example.test"
    login = MessageType.LOGIN_REQUEST
    send_code = MessageType.EMAIL_ADDRESS_UPDATE_CODE_REQUEST
    update = MessageType.EMAIL_ADDRESS_UPDATE_REQUEST
    alice = dispatch(app, login, {"username": "alice", "password": "alice_pw", "device_id": "email-alice"})["payload"]
    bob = dispatch(app, login, {"username": "bob", "password": "bob_pw", "device_id": "email-bob"})["payload"]
    assert dispatch(app, send_code, {"email": address})["payload"]["code"] == "invalid_session"
    assert dispatch(app, send_code, {"email": address}, alice)["type"] == "email_address_update_code_response"
    alice_code = {"email": address.upper(), "email_code": mailbox[address], "password": "alice_pw"}
    assert dispatch(app, update, {**alice_code, "password": "bob_pw"}, bob)["payload"]["code"] == "invalid_email_code"
    assert dispatch(app, update, {**alice_code, "password": "wrong"}, alice)["payload"]["code"] == "invalid_credentials"
    assert dispatch(app, update, alice_code, alice)["payload"]["email"] == address
    assert dispatch(app, MessageType.PROFILE_GET_REQUEST, {}, alice)["payload"]["email"] == address
    assert dispatch(app, MessageType.PROFILE_GET_REQUEST, {}, bob)["payload"]["email"] == ""
    assert not dispatch(app, MessageType.USER_SEARCH_REQUEST, {"query": address}, bob)["payload"]["results"]

    assert dispatch(app, MessageType.EMAIL_PASSWORD_RESET_CODE_REQUEST, {"email": address})["type"] == (
        "email_password_reset_code_response"
    )
    stale_reset_code = reset_mailbox[address]
    assert dispatch(app, send_code, {"email": address}, bob)["type"] == "email_address_update_code_response"
    bob_code = {"email": address, "email_code": mailbox[address], "password": "bob_pw"}
    assert dispatch(app, update, bob_code, bob)["payload"]["code"] == "email_taken"

    secret, _ = app.two_fa_service.begin_enable(alice["user_id"])
    factor = generate_totp_code(secret, at=clock())
    app.two_fa_service.confirm_enable(alice["user_id"], factor)
    assert dispatch(app, send_code, {"email": updated_address}, alice)["type"] == "email_address_update_code_response"
    changed = {"email": updated_address, "email_code": mailbox[updated_address], "password": "alice_pw"}
    assert dispatch(app, update, changed, alice)["payload"]["code"] == "two_fa_required"
    assert dispatch(app, update, {**changed, "two_fa_code": factor}, alice)["payload"]["email"] == updated_address
    assert dispatch(app, update, bob_code, bob)["payload"]["email"] == address
    stale = dispatch(app, MessageType.EMAIL_PASSWORD_RESET_REQUEST, {
        "email": address, "email_code": stale_reset_code, "new_password": "fixture-stale-password",
    })
    assert stale["payload"]["code"] == "invalid_email_code"

    if storage:
        app = ServerApplication(clock=clock, **storage)
    alice_login = {"username": updated_address, "password": "alice_pw", "device_id": "email-alice", "two_fa_code": factor}
    assert dispatch(app, login, alice_login)["payload"]["user_id"] == alice["user_id"]
    assert dispatch(app, login, {**alice_login, "username": "alice"})["payload"]["user_id"] == alice["user_id"]
    assert dispatch(app, login, {**alice_login, "username": address})["payload"]["code"] == "invalid_credentials"
    bob_login = {"username": address, "password": "bob_pw", "device_id": "email-bob"}
    assert dispatch(app, login, bob_login)["payload"]["user_id"] == bob["user_id"]


if __name__ == "__main__":
    check_delivery()
    check_registration()
    check_registration_transaction()
    check_existing_account_email_update()
    with TemporaryDirectory(prefix="email-registration-") as directory:
        check_registration(state_file=str(Path(directory) / "state.json"))
        check_registration(db_file=str(Path(directory) / "state.sqlite3"))
        check_existing_account_email_update(state_file=str(Path(directory) / "address-update.json"))
        check_existing_account_email_update(db_file=str(Path(directory) / "address-update.sqlite3"))
    print("[ok] verified email registration, sign-in, binding, address changes, privacy, 2FA and durable reload")
