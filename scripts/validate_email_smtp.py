"""Real CLI/TCP account workflows with an owned TLS SMTP sink, never external mail."""
from __future__ import annotations

import argparse
import base64
from email import policy
from email.parser import BytesParser
import json
from pathlib import Path
import re
import socketserver
import ssl
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.generate_tls_dev_cert import generate_self_signed_cert
from scripts.validate_connection_resume import Peer
from scripts.validate_server_entrypoint import cli_server
from server.server.protocol import MessageType as T

SMTP_USER = "owned-smtp"
SMTP_PASSWORD = "owned-smtp-fixture-password"
PASSWORD = "owned-account-fixture-password"
NEW_PASSWORD = "owned-account-replacement-password"
SMTP_COMMANDS = frozenset({"EHLO", "HELO", "AUTH", "QUIT", "MAIL", "RCPT", "DATA"})
SUBJECTS = {
    "registration": "Verify your account email",
    "address_update": "Verify your new account email",
    "password_reset": "Reset your account password",
}


class SmtpHandler(socketserver.StreamRequestHandler):
    def setup(self) -> None:
        self.server.record_phase("socket-accepted")
        self.server.stage = "tls-handshake"
        self.server.handshake_pending = True
        self.request.settimeout(5)
        self.server.record_phase("tls-handshake-started")
        self.request = self.server.tls.wrap_socket(self.request, server_side=True)
        self.server.handshake_pending = False
        self.server.tls_versions.append(self.request.version())
        super().setup()
        self.server.record_phase("tls-ready")

    def reply(self, text: str) -> None:
        code = text[:3] if re.fullmatch(r"[0-9]{3}", text[:3]) else "OTHER"
        self.server.record_phase("reply-" + code + "-started")
        self.wfile.write((text + "\r\n").encode("ascii"))
        self.wfile.flush()
        self.server.record_phase("reply-" + code + "-sent")

    def handle(self) -> None:
        authenticated = False
        recipient = ""
        self.reply("220 owned-loopback SMTP")
        while True:
            raw = self.rfile.readline(65537)
            if not raw:
                return
            assert len(raw) <= 65536 and raw.endswith(b"\n"), "Invalid fixture SMTP line"
            command, _, argument = raw.decode("ascii").strip().partition(" ")
            command = command.upper()
            label = command if command in SMTP_COMMANDS else "OTHER"
            self.server.stage = label
            self.server.record_phase("command-" + label)
            if command in ("EHLO", "HELO"):
                self.reply("250-owned-loopback\r\n250-AUTH PLAIN\r\n250 SIZE 65536")
            elif command == "AUTH":
                mechanism, _, encoded = argument.partition(" ")
                assert mechanism.upper() == "PLAIN", "Unexpected fixture SMTP authentication"
                credentials = base64.b64decode(encoded, validate=True)
                authenticated = credentials == ("\0" + SMTP_USER + "\0" + SMTP_PASSWORD).encode()
                if authenticated:
                    self.server.auth_successes += 1
                    self.reply("235 Authentication successful")
                else:
                    self.server.auth_failures += 1
                    self.reply("535 Authentication failed")
            elif command == "QUIT":
                self.reply("221 Bye")
                return
            elif not authenticated:
                self.reply("530 Authentication required")
            elif command == "MAIL":
                assert argument.lower().startswith("from:<sender@example.test>"), "Unexpected sender"
                recipient = ""
                self.reply("250 Sender accepted")
            elif command == "RCPT":
                match = re.fullmatch(r"to:<([a-z0-9+_.-]+@example\.test)>", argument, re.I)
                assert match, "SMTP fixture only accepts owned example.test recipients"
                recipient = match.group(1).lower()
                self.reply("250 Recipient accepted")
            elif command == "DATA":
                assert recipient, "SMTP DATA without owned recipient"
                self.reply("354 End with dot")
                data = bytearray()
                while True:
                    line = self.rfile.readline(65537)
                    assert line and len(line) <= 65536, "Invalid fixture SMTP DATA"
                    if line == b".\r\n":
                        break
                    data.extend(line[1:] if line.startswith(b"..") else line)
                    assert len(data) <= 65536, "Oversized fixture SMTP message"
                message = BytesParser(policy=policy.default).parsebytes(bytes(data))
                assert str(message["To"]).lower() == recipient
                assert str(message["From"]) == "sender@example.test"
                self.server.messages.append(message)
                self.reply("250 Message accepted")
            elif command == "RSET":
                recipient = ""
                self.reply("250 Reset")
            else:
                raise AssertionError("Unexpected fixture SMTP command")


class OwnedSmtpServer(socketserver.TCPServer):
    def __init__(self, cert: Path, key: Path, evidence: Path) -> None:
        self.evidence = evidence
        self.started_monotonic = time.monotonic()
        self.timeline: list[dict[str, str | float]] = []
        self.stage = "not-connected"
        self.tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.tls.load_cert_chain(cert, key)
        self.messages = []
        self.tls_versions = []
        self.auth_successes = 0
        self.auth_failures = 0
        self.handshake_failures = 0
        self.handshake_pending = False
        self.handshake_errors = []
        self.errors = []
        super().__init__(("127.0.0.1", 0), SmtpHandler)
        self.thread = threading.Thread(target=self.serve_forever, daemon=True)

    def record_phase(self, phase: str) -> None:
        self.timeline.append({
            "phase": phase,
            "elapsed_ms": round((time.monotonic() - self.started_monotonic) * 1000, 3),
        })

    def handle_error(self, request, client_address) -> None:
        error = sys.exc_info()[1]
        observation = {"type": type(error).__name__, "errno": getattr(error, "errno", None),
                       "stage": self.stage, "handshake_pending": self.handshake_pending}
        if (self.handshake_pending and self.stage == "tls-handshake"
                and isinstance(error, (ssl.SSLError, ConnectionResetError))):
            self.handshake_failures += 1
            self.handshake_errors.append(observation)
        else:
            self.errors.append(observation)
        self.handshake_pending = False

    def __enter__(self) -> OwnedSmtpServer:
        self.thread.start()
        return self

    def __exit__(self, exc_type: object, *_: object) -> None:
        self.record_phase("shutdown-started")
        self.shutdown()
        self.server_close()
        self.thread.join(timeout=5)
        if not self.thread.is_alive():
            self.record_phase("server-stopped")
        (self.evidence / "transport.json").write_text(json.dumps({
            "stage": self.stage, "handshake_pending": self.handshake_pending,
            "timeline": self.timeline, "openssl_version": ssl.OPENSSL_VERSION,
            "accepted_messages": len(self.messages), "auth_successes": self.auth_successes,
            "auth_failures": self.auth_failures, "handshake_failures": self.handshake_failures,
            "handshake_errors": self.handshake_errors,
            "tls_versions": self.tls_versions, "errors": self.errors,
            "thread_stopped": not self.thread.is_alive(), "primary_failure": exc_type is not None,
        }, indent=2) + "\n", encoding="utf-8")
        assert not self.thread.is_alive(), "Owned SMTP thread did not stop"
        if exc_type is None:
            assert not self.errors, "Unexpected owned SMTP handler error"

    def environment(self, cert: Path) -> dict[str, str]:
        return {
            "TELEGRAM_EMAIL_SMTP_HOST": "127.0.0.1",
            "TELEGRAM_EMAIL_SMTP_PORT": str(self.server_address[1]),
            "TELEGRAM_EMAIL_SMTP_FROM": "sender@example.test",
            "TELEGRAM_EMAIL_SMTP_USER": SMTP_USER,
            "TELEGRAM_EMAIL_SMTP_PASSWORD": SMTP_PASSWORD,
            "SSL_CERT_FILE": str(cert),
        }

    def code(self, recipient: str, purpose: str) -> str:
        message = self.messages[-1]
        assert str(message["To"]).lower() == recipient
        assert str(message["Subject"]) == SUBJECTS[purpose]
        match = re.fullmatch(r"Your .+ code is ([0-9]{6})\. It expires in five minutes\.\n",
                             message.get_content().replace("\r\n", "\n"))
        assert match, "SMTP message did not contain the expected verification code"
        return match.group(1)


def verify_handshake_observations() -> int:
    cases = (
        (ssl.SSLError("Owned rejected handshake"), True, "tls-handshake", True),
        (ConnectionResetError(10054, "Owned rejected handshake reset"), True, "tls-handshake", True),
        (TimeoutError("Owned unexpected timeout"), True, "tls-handshake", False),
        (ConnectionResetError(10054, "Owned late reset"), False, "tls-handshake", False),
        (ssl.SSLError("Owned authenticated stream error"), False, "AUTH", False),
        (ConnectionResetError(10054, "Owned greeting reset"), True, "EHLO", False),
    )
    for error, pending, stage, expected in cases:
        # Exercise the actual recorder without opening sockets for these fixture-only states.
        observer = object.__new__(OwnedSmtpServer)
        observer.stage = stage
        observer.handshake_pending = pending
        observer.handshake_errors = []
        observer.handshake_failures = 0
        observer.errors = []
        try:
            raise error
        except (ssl.SSLError, ConnectionResetError, TimeoutError):
            observer.handle_error(None, None)
        assert observer.handshake_failures == int(expected)
        assert len(observer.handshake_errors) == int(expected)
        assert len(observer.errors) == int(not expected)
        assert not observer.handshake_pending
        recorded = observer.handshake_errors or observer.errors
        assert recorded[0]["type"] == type(error).__name__
        assert recorded[0]["handshake_pending"] is pending
    print("[ok] fixture-only pending TLS alert/reset and unexpected timeout/post-handshake/auth/greeting controls")
    return len(cases)


def response(peer: Peer, kind: T, payload: dict, expected: str, **identity) -> dict:
    result = peer.request(kind, payload, **identity)
    assert result["type"] == expected, f"Unexpected {kind.value} response: {result['type']}"
    return result["payload"]


def rejected(peer: Peer, kind: T, payload: dict, code: str, **identity) -> None:
    result = response(peer, kind, payload, "error", **identity)
    assert result["code"] == code, f"Unexpected {kind.value} error code: {result['code']}"


def register(peer: Peer, smtp: OwnedSmtpServer, email: str, device: str) -> None:
    result = response(peer, T.EMAIL_REGISTRATION_CODE_REQUEST, {"email": email.upper()},
                      "email_registration_code_response")
    assert result == {"code_length": 6, "expires_in_seconds": 300}
    account = response(peer, T.REGISTER_REQUEST, {
        "username": email, "password": PASSWORD, "display_name": device,
        "device_id": device, "email_code": smtp.code(email, "registration"),
    }, "register_response")
    peer.credential = account["session_id"]
    peer.actor = account["user_id"]


def verify_storage(root: Path, evidence: Path, storage: str,
                   smtp: OwnedSmtpServer, environment: dict[str, str]) -> dict:
    root.mkdir()
    before = len(smtp.messages)
    email = "owner-" + storage + "@example.test"
    updated = "updated-" + storage + "@example.test"
    bob_email = "bob-" + storage + "@example.test"
    with cli_server(root, evidence, storage + "-first", storage, None, no_seed=True,
                    environment_overrides=environment) as (first, address):
        with Peer(address) as owner, Peer(address) as bob, Peer(address) as public:
            register(owner, smtp, email, "smtp-owner")
            register(bob, smtp, bob_email, "smtp-bob")
            rejected(public, T.EMAIL_ADDRESS_UPDATE_CODE_REQUEST, {"email": updated}, "invalid_session")
            response(owner, T.EMAIL_ADDRESS_UPDATE_CODE_REQUEST, {"email": updated},
                     "email_address_update_code_response")
            change = {"email": updated, "email_code": smtp.code(updated, "address_update"),
                      "password": PASSWORD}
            rejected(bob, T.EMAIL_ADDRESS_UPDATE_REQUEST, change, "invalid_email_code")
            rejected(owner, T.EMAIL_ADDRESS_UPDATE_REQUEST, {**change, "password": "wrong"},
                     "invalid_credentials")
            assert response(owner, T.EMAIL_ADDRESS_UPDATE_REQUEST, change,
                            "email_address_update_response")["email"] == updated
            assert response(owner, T.PROFILE_GET_REQUEST, {}, "profile_response")["email"] == updated
            assert response(bob, T.PROFILE_GET_REQUEST, {}, "profile_response")["email"] == bob_email
            rejected(public, T.LOGIN_REQUEST, {"username": email, "password": PASSWORD,
                     "device_id": "smtp-old-address"}, "invalid_credentials")
            response(public, T.EMAIL_PASSWORD_RESET_CODE_REQUEST, {"email": updated},
                     "email_password_reset_code_response")
            reset = {"email": updated, "email_code": smtp.code(updated, "password_reset"),
                     "new_password": NEW_PASSWORD}
            rejected(public, T.EMAIL_PASSWORD_RESET_REQUEST, {**reset, "email_code": "invalid"},
                     "invalid_email_code")
            assert response(public, T.EMAIL_PASSWORD_RESET_REQUEST, reset,
                            "email_password_reset_response")["revoked_sessions"] == 1
            rejected(owner, T.CONVERSATION_SYNC, {}, "invalid_session")
            ended, = [event for event in owner.pending if event["type"] == "session_ended"]
            assert ended["session_id"] == owner.credential and ended["actor_user_id"] == owner.actor
            assert ended["payload"] == {"reason": "password_reset"}
            response(bob, T.CONVERSATION_SYNC, {}, "conversation_sync")
            assert not any(event["type"] == "session_ended" for event in bob.pending)
            rejected(public, T.EMAIL_PASSWORD_RESET_REQUEST, reset, "invalid_email_code")
            owner_id, owner_sid = owner.actor, owner.credential
            bob_id, bob_sid = bob.actor, bob.credential
        first_pid = first.pid
    with cli_server(root, evidence, storage + "-restart", storage, None, no_seed=True,
                    environment_overrides=environment) as (second, address):
        assert first.poll() is not None and first_pid != second.pid
        with Peer(address) as login:
            credentials = {"username": updated, "password": PASSWORD, "device_id": "smtp-restored"}
            rejected(login, T.LOGIN_REQUEST, credentials, "invalid_credentials")
            account = response(login, T.LOGIN_REQUEST, {**credentials, "password": NEW_PASSWORD},
                               "login_response")
            assert account["user_id"] == owner_id
            rejected(login, T.CONVERSATION_SYNC, {}, "invalid_session",
                     credential=owner_sid, actor=owner_id)
            response(login, T.CONVERSATION_SYNC, {}, "conversation_sync", credential=bob_sid, actor=bob_id)
            assert response(login, T.PROFILE_GET_REQUEST, {}, "profile_response",
                            credential=account["session_id"], actor=owner_id)["email"] == updated
        second_pid = second.pid
    assert len(smtp.messages) - before == 4
    print(f"[ok] real TLS SMTP {storage}: three purposes, account isolation, revocation and PID restart")
    return {"storage": storage, "first_pid": first_pid, "second_pid": second_pid,
            "accepted_messages": 4, "account_boundary": True, "durable_restart": True}


def verify_delivery_failure(root: Path, evidence: Path, name: str,
                            smtp: OwnedSmtpServer, environment: dict[str, str]) -> dict:
    root.mkdir()
    before = len(smtp.messages)
    with cli_server(root, evidence, name, "json", None, no_seed=True,
                    environment_overrides=environment) as (_, address):
        with Peer(address) as peer:
            email = name + "@example.test"
            rejected(peer, T.EMAIL_REGISTRATION_CODE_REQUEST, {"email": email}, "email_delivery_failed")
            rejected(peer, T.REGISTER_REQUEST, {"username": email, "password": PASSWORD,
                     "display_name": "Not created", "device_id": name, "email_code": "000000"},
                     "invalid_email_code")
            rejected(peer, T.LOGIN_REQUEST, {"username": email, "password": PASSWORD,
                     "device_id": name}, "invalid_credentials")
    assert len(smtp.messages) == before
    print(f"[ok] real SMTP {name}: structured failure, no accepted mail or account")
    return {"case": name, "delivery_failed": True, "no_account": True, "accepted_messages": 0}


def verify_phase_timeline(smtp: OwnedSmtpServer) -> dict:
    assert smtp.timeline and all(set(row) == {"phase", "elapsed_ms"} for row in smtp.timeline)
    phases = [row["phase"] for row in smtp.timeline]
    elapsed = [row["elapsed_ms"] for row in smtp.timeline]
    assert all(isinstance(value, float) and value >= 0 for value in elapsed)
    assert elapsed == sorted(elapsed)
    allowed = {
        "socket-accepted", "tls-handshake-started", "tls-ready",
        "shutdown-started", "server-stopped",
    }
    allowed.update("command-" + command for command in SMTP_COMMANDS | {"OTHER"})
    assert all(
        phase in allowed or re.fullmatch(r"reply-(?:[0-9]{3}|OTHER)-(?:started|sent)", phase)
        for phase in phases
    )
    assert phases[0] == "socket-accepted" and phases[-1] == "server-stopped"
    assert phases.count("tls-ready") == len(smtp.tls_versions)
    assert phases.count("reply-220-sent") == len(smtp.tls_versions)
    assert phases.count("command-AUTH") == smtp.auth_successes + smtp.auth_failures
    assert phases.count("command-DATA") == len(smtp.messages)
    assert phases.index("tls-ready") < phases.index("reply-220-sent") < phases.index("command-AUTH")
    serialized = json.dumps(smtp.timeline)
    assert all(secret not in serialized for secret in (SMTP_PASSWORD, PASSWORD, NEW_PASSWORD))
    return {"events": len(phases), "ordered": True, "only_safe_phase_labels_and_elapsed_ms": True}


def verify(evidence: Path) -> None:
    observation_controls = verify_handshake_observations()
    with tempfile.TemporaryDirectory(prefix="owned-email-smtp-") as directory:
        root = Path(directory)
        cert, key = generate_self_signed_cert(cert_file=root / "smtp-cert.pem",
                                              key_file=root / "smtp-key.pem")
        other_cert, _ = generate_self_signed_cert(cert_file=root / "other-cert.pem",
                                                   key_file=root / "other-key.pem")
        with OwnedSmtpServer(cert, key, evidence) as smtp:
            environment = smtp.environment(cert)
            stores = [verify_storage(root / storage, evidence, storage, smtp, environment)
                      for storage in ("json", "sqlite")]
            failures = [verify_delivery_failure(root / "untrusted-cert", evidence, "untrusted-cert",
                        smtp, {**environment, "SSL_CERT_FILE": str(other_cert)}),
                        verify_delivery_failure(root / "wrong-login", evidence, "wrong-login",
                        smtp, {**environment, "TELEGRAM_EMAIL_SMTP_PASSWORD": "wrong-fixture-password"})]
            assert smtp.auth_successes == 8 and smtp.auth_failures == 1
            assert smtp.handshake_failures == 1 and not smtp.errors
            assert len(smtp.handshake_errors) == 1 and len(smtp.tls_versions) == 9
            assert len(smtp.messages) == 8 and all(smtp.tls_versions)
            proof = {"passed": True, "stores": stores, "failures": failures,
                     "accepted_messages": len(smtp.messages), "auth_successes": smtp.auth_successes,
                     "auth_failures": smtp.auth_failures, "handshake_failures": smtp.handshake_failures,
                     "handshake_errors": smtp.handshake_errors,
                     "tls_connection_count": len(smtp.tls_versions),
                     "fixture_only_observation_controls": observation_controls,
                     "tls_versions": sorted(set(smtp.tls_versions)),
                     "subjects": [str(message["Subject"]) for message in smtp.messages],
                     "external_delivery": False, "system_trust_changed": False,
                     "boundary": "Actual CLI/TCP/TLS SMTP integration with owned sink/cert/accounts; "
                                 "JSON/SQLite only, no external provider or desktop acceptance."}
        proof["smtp_phase_evidence"] = verify_phase_timeline(smtp)
        (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    arguments = parser.parse_args()
    if arguments.evidence_dir is None:
        with tempfile.TemporaryDirectory(prefix="email-smtp-evidence-") as directory:
            verify(Path(directory))
    else:
        arguments.evidence_dir.mkdir(parents=True, exist_ok=False)
        verify(arguments.evidence_dir.resolve())


if __name__ == "__main__":
    main()
