"""Verify ownership of an email address before creating an account."""

from __future__ import annotations

import os
import re
import secrets
import smtplib
import ssl
import threading
import time
from collections.abc import Callable, Iterator
from contextlib import contextmanager
from dataclasses import dataclass
from email.message import EmailMessage

from ..protocol import ErrorCode, ServiceError


_EMAIL = re.compile(
    r"[a-z0-9!#$%&'*+/=?^_`{|}~-]+(?:\.[a-z0-9!#$%&'*+/=?^_`{|}~-]+)*"
    r"@(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+"
    r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?"
)
_CODE_LENGTH = 6
_CODE_TTL = 300
_RESEND_INTERVAL = 30
_MAX_ATTEMPTS = 5
_MAX_PENDING = 1024


def canonical_email(value: str) -> str:
    normalized = value.strip().lower() if isinstance(value, str) and value.isascii() else ""
    if len(normalized) > 254 or len(normalized.split("@", 1)[0]) > 64 or not _EMAIL.fullmatch(normalized):
        raise ServiceError(ErrorCode.INVALID_EMAIL_ADDRESS)
    return normalized


def configured_email_sender(*, purpose: str = "registration") -> Callable[[str, str], None] | None:
    host = os.environ.get("TELEGRAM_EMAIL_SMTP_HOST", "").strip()
    if not host:
        return None
    port = int(os.environ.get("TELEGRAM_EMAIL_SMTP_PORT", "465"))
    if not 1 <= port <= 65535:
        raise ValueError("TELEGRAM_EMAIL_SMTP_PORT must be between 1 and 65535.")
    sender = canonical_email(os.environ.get("TELEGRAM_EMAIL_SMTP_FROM", ""))
    username = os.environ.get("TELEGRAM_EMAIL_SMTP_USER", "")
    password = os.environ.get("TELEGRAM_EMAIL_SMTP_PASSWORD", "")
    if bool(username) != bool(password):
        raise ValueError("Configure both SMTP credentials or omit both.")

    subject, detail = {
        "registration": ("Verify your account email", "account verification"),
        "password_reset": ("Reset your account password", "password reset"),
        "address_update": ("Verify your new account email", "email change"),
    }[purpose]

    def send(address: str, code: str) -> None:
        message = EmailMessage()
        message["From"] = sender
        message["To"] = address
        message["Subject"] = subject
        message.set_content(f"Your {detail} code is {code}. It expires in five minutes.")
        try:
            with smtplib.SMTP_SSL(host, port, timeout=5, context=ssl.create_default_context()) as smtp:
                if username:
                    smtp.login(username, password)
                smtp.send_message(message)
        except OSError:
            raise ServiceError(ErrorCode.EMAIL_DELIVERY_FAILED) from None

    return send


@dataclass(slots=True)
class _Challenge:
    code: str
    issued_at: float
    attempts: int = 0
    delivered: bool = False


class EmailChallenge:
    def __init__(
        self,
        sender: Callable[[str, str], None] | None,
        *,
        unavailable: ErrorCode = ErrorCode.EMAIL_REGISTRATION_UNAVAILABLE,
        clock: Callable[[], float] = time.time,
    ) -> None:
        self._sender = sender
        self._clock = clock
        self._unavailable = unavailable
        self._lock = threading.Lock()
        self._pending: dict[tuple[str, str], _Challenge] = {}

    def request(self, email: str, *, scope: str = "") -> tuple[int, int]:
        email = canonical_email(email)
        key = (scope, email)
        if self._sender is None:
            raise ServiceError(self._unavailable)

        with self._lock:
            now = self._clock()
            self._pending = {pending_key: attempt for pending_key, attempt in self._pending.items()
                             if now - attempt.issued_at < _CODE_TTL}
            previous = self._pending.get(key)
            if ((previous and now - previous.issued_at < _RESEND_INTERVAL)
                    or (previous is None and len(self._pending) >= _MAX_PENDING)):
                raise ServiceError(ErrorCode.RATE_LIMITED)
            attempt = _Challenge(f"{secrets.randbelow(10 ** _CODE_LENGTH):0{_CODE_LENGTH}d}", now)
            self._pending[key] = attempt
        self._sender(email, attempt.code)
        with self._lock:
            attempt.delivered = True
        return _CODE_LENGTH, _CODE_TTL

    @contextmanager
    def confirm(self, email: str, code: str, *, scope: str = "") -> Iterator[None]:
        if self._sender is None:
            raise ServiceError(self._unavailable)
        key = (scope, email)
        with self._lock:
            attempt = self._pending.get(key)
            if (not attempt or not attempt.delivered or self._clock() - attempt.issued_at >= _CODE_TTL
                    or attempt.attempts >= _MAX_ATTEMPTS):
                raise ServiceError(ErrorCode.INVALID_EMAIL_CODE)
            if not isinstance(code, str) or not code.isascii() or not secrets.compare_digest(attempt.code, code):
                attempt.attempts += 1
                raise ServiceError(ErrorCode.INVALID_EMAIL_CODE)
            yield
            self._pending.pop(key, None)
