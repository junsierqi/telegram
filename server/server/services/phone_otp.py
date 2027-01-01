"""Phone OTP issuance, delivery and verification."""
from __future__ import annotations

import base64
import os
import re
import secrets
import threading
import time
from collections import deque
from dataclasses import dataclass
from typing import Callable, Mapping, Optional, Protocol
from urllib.error import HTTPError
from urllib.parse import urlencode
from urllib.request import Request, build_opener, HTTPRedirectHandler

from ..crypto import hash_password
from ..profile_names import profile_full_name
from ..protocol import ErrorCode, ServiceError
from ..state import DeviceRecord, InMemoryState, SessionRecord, UserRecord
from .auth import new_session_id, require_second_factor


CODE_LENGTH = 6
CODE_TTL_SECONDS = 300
RESEND_COOLDOWN_SECONDS = 30
MAX_VERIFY_ATTEMPTS = 5
# E.164 allows up to 15 digits after the leading "+", at least 7 in practice.
_PHONE_E164 = re.compile(r"^\+[1-9][0-9]{6,14}\Z")


@dataclass
class _OtpRecord:
    code: str
    issued_at: float
    expires_at: float
    attempts: int = 0
    exhausted: bool = False
    delivered: bool = False


@dataclass
class SentOtp:
    """Mock receipt entry for tests / local debugging."""
    phone_number: str
    code: str
    issued_at_ms: int


class Sender(Protocol):
    name: str

    def send(self, phone_number: str, code: str) -> None:
        ...  # pragma: no cover


class MockSender:
    """Local test sender. An optional explicit stream shows the fixture codes."""

    name = "mock"

    def __init__(self, stream=None) -> None:
        self._stream = stream
        self.outbox: deque[SentOtp] = deque(maxlen=256)

    def send(self, phone_number: str, code: str) -> None:
        if self._stream is not None:
            self._stream.write(f"[otp:mock] -> {phone_number} code={code}\n")
        self.outbox.append(SentOtp(
            phone_number=phone_number,
            code=code,
            issued_at_ms=int(time.time() * 1000),
        ))

    def latest_for(self, phone_number: str) -> Optional[SentOtp]:
        for entry in reversed(self.outbox):
            if entry.phone_number == phone_number:
                return entry
        return None


class DisabledSender:
    name = "disabled"

    def send(self, phone_number: str, code: str) -> None:
        raise ServiceError(ErrorCode.PHONE_OTP_UNAVAILABLE)


class _NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


class TwilioSender:
    name = "twilio"

    def __init__(self, account_sid: str, auth_token: str, from_number: str) -> None:
        if not re.fullmatch(r"AC[0-9a-fA-F]{32}", account_sid):
            raise ValueError("TELEGRAM_SMS_ACCOUNT_SID must be a Twilio account SID.")
        if not auth_token or not _PHONE_E164.fullmatch(from_number):
            raise ValueError("Twilio requires TELEGRAM_SMS_AUTH_TOKEN and an E.164 TELEGRAM_SMS_FROM_NUMBER.")
        self._url = f"https://api.twilio.com/2010-04-01/Accounts/{account_sid}/Messages.json"
        self._authorization = "Basic " + base64.b64encode(f"{account_sid}:{auth_token}".encode()).decode("ascii")
        self._from_number = from_number
        self._opener = build_opener(_NoRedirect())

    def send(self, phone_number: str, code: str) -> None:
        body = urlencode({
            "From": self._from_number,
            "To": phone_number,
            "Body": f"Your sign-in code is {code}.",
            "ValidityPeriod": CODE_TTL_SECONDS,
        }).encode("ascii")
        request = Request(self._url, data=body, headers={
            "Authorization": self._authorization,
            "Content-Type": "application/x-www-form-urlencoded",
        })
        try:
            with self._opener.open(request, timeout=5) as response:
                if response.status == 201:
                    return
        except HTTPError as exc:
            exc.close()
        except OSError:
            pass
        raise ServiceError(ErrorCode.PHONE_OTP_DELIVERY_FAILED)


def configured_sender(environment: Mapping[str, str] | None = None) -> Sender:
    env = os.environ if environment is None else environment
    provider = env.get("TELEGRAM_SMS_PROVIDER", "disabled").strip().lower()
    if provider == "disabled":
        return DisabledSender()
    if provider == "twilio":
        return TwilioSender(
            env.get("TELEGRAM_SMS_ACCOUNT_SID", ""),
            env.get("TELEGRAM_SMS_AUTH_TOKEN", ""),
            env.get("TELEGRAM_SMS_FROM_NUMBER", ""),
        )
    raise ValueError("TELEGRAM_SMS_PROVIDER must be disabled or twilio.")


class PhoneOtpService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        sender: Optional[Sender] = None,
        clock: Callable[[], float] | None = None,
    ) -> None:
        self._state = state
        self._sender = sender or MockSender()
        self._clock = clock or time.time
        self._codes: dict[str, _OtpRecord] = {}
        # ThreadedTCPServer can run two dispatch calls in parallel. The
        # request_code / verify_code paths both mutate _codes (and verify
        # increments record.attempts non-atomically), so an unlocked path
        # could under-count attempts and let an attacker exceed
        # MAX_VERIFY_ATTEMPTS. One lock covers everything inside this
        # service since contention is low (one OTP per phone per 30 s).
        self._lock = threading.Lock()

    @property
    def sender(self) -> Sender:
        return self._sender

    # ---- request ----

    def request_code(self, phone_number: str) -> tuple[int, int]:
        if not phone_number or not _PHONE_E164.match(phone_number):
            raise ServiceError(ErrorCode.INVALID_PHONE_NUMBER)
        if isinstance(self._sender, DisabledSender):
            raise ServiceError(ErrorCode.PHONE_OTP_UNAVAILABLE)
        now = self._clock()
        with self._lock:
            # Opportunistic purge: every request_code drops every entry that
            # has already expired. Bounds _codes growth at "active flows in
            # the last 5 minutes" instead of letting it accumulate forever
            # for phones that never verify.
            self._codes = {
                phone: rec for phone, rec in self._codes.items()
                if rec.expires_at >= now
            }
            existing = self._codes.get(phone_number)
            if existing is not None and (now - existing.issued_at) < RESEND_COOLDOWN_SECONDS:
                raise ServiceError(ErrorCode.PHONE_OTP_RATE_LIMITED)
            # secrets.choice gives uniform 0-9 digits without seeded RNG bias.
            code = "".join(secrets.choice("0123456789") for _ in range(CODE_LENGTH))
            record = _OtpRecord(
                code=code,
                issued_at=now,
                expires_at=now + CODE_TTL_SECONDS,
            )
            self._codes[phone_number] = record
        self._sender.send(phone_number, code)
        with self._lock:
            record.delivered = True
        return CODE_LENGTH, CODE_TTL_SECONDS

    # ---- verify ----

    def verify_code(
        self, phone_number: str, code: str, *, device_id: str, display_name: str = "",
        two_fa_code: str = "",
        require_signup: bool = False,
        first_name: str | None = None,
        last_name: str | None = None,
    ) -> tuple[UserRecord, str, bool]:
        if not isinstance(require_signup, bool):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        name_parts = None
        if first_name is not None or last_name is not None:
            if not require_signup:
                raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
            try:
                profile_full_name(first_name, last_name)
            except ValueError:
                raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD) from None
            name_parts = (first_name, last_name)
        if not phone_number or not _PHONE_E164.match(phone_number):
            raise ServiceError(ErrorCode.INVALID_PHONE_NUMBER)
        if isinstance(self._sender, DisabledSender):
            raise ServiceError(ErrorCode.PHONE_OTP_UNAVAILABLE)
        now = self._clock()
        with self._lock:
            record = self._codes.get(phone_number)
            if record is None or not record.delivered:
                raise ServiceError(ErrorCode.INVALID_OTP_CODE)
            if now > record.expires_at:
                self._codes.pop(phone_number, None)
                raise ServiceError(ErrorCode.OTP_EXPIRED)
            if record.exhausted:
                raise ServiceError(ErrorCode.OTP_ATTEMPTS_EXHAUSTED)
            if not isinstance(code, str) or not code.isascii() or not secrets.compare_digest(record.code, code):
                record.attempts += 1
                if record.attempts >= MAX_VERIFY_ATTEMPTS:
                    record.exhausted = True
                    raise ServiceError(ErrorCode.OTP_ATTEMPTS_EXHAUSTED)
                raise ServiceError(ErrorCode.INVALID_OTP_CODE)
            user = self._phone_user(phone_number)
            if user is not None:
                require_second_factor(user, two_fa_code, now)
            existing_device = self._state.devices.get(device_id)
            if existing_device is not None and (user is None or existing_device.user_id != user.user_id):
                raise ServiceError(ErrorCode.DEVICE_ID_TAKEN)

            # A valid code can open signup without creating a durable identity
            # or consuming the challenge. Legacy callers retain immediate signup.
            if user is None and require_signup and name_parts is None:
                raise ServiceError(ErrorCode.PHONE_SIGNUP_REQUIRED)
            session_id = new_session_id(self._state)
            new_account = user is None
            # Keep staged authentication private from every whole-state save
            # until it is durable or restored, following the state's lock order.
            with self._state.persistence_guard():
                if user is None:
                    user = self._create_phone_user(phone_number, display_name, name_parts=name_parts)
                device = None
                reactivating = existing_device is not None and not existing_device.active
                try:
                    device = self._upsert_device(user.user_id, device_id)
                    if reactivating:
                        device.active = True
                    self._state.sessions[session_id] = SessionRecord(
                        session_id=session_id,
                        user_id=user.user_id,
                        device_id=device.device_id,
                        last_seen_at=now,
                    )
                    self._state.save_runtime_state()
                except Exception:
                    self._state.sessions.pop(session_id, None)
                    if existing_device is None and device is not None:
                        self._state.devices.pop(device.device_id, None)
                    elif reactivating:
                        existing_device.active = False
                    if new_account:
                        self._state.users.pop(user.user_id, None)
                    raise ServiceError(
                        ErrorCode.UNKNOWN, "Could not save the sign-in session. Try again."
                    ) from None
                # A failed write leaves the delivered code valid for a retry.
                self._codes.pop(phone_number, None)
                return user, session_id, new_account

    # ---- helpers ----

    def _phone_user(self, phone_number: str) -> Optional[UserRecord]:
        username = f"phone:{phone_number}"
        return next((user for user in self._state.users.values() if user.username == username), None)

    def _create_phone_user(
        self, phone_number: str, display_name: str, *,
        name_parts: tuple[str, str] | None = None,
    ) -> UserRecord:
        if name_parts is None:
            display_name = display_name.strip()
            if len(display_name) > 64:
                raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        else:
            display_name = profile_full_name(*name_parts)
        user_id = self._next_user_id()
        user = UserRecord(
            user_id=user_id,
            username=f"phone:{phone_number}",
            # No password — phone-OTP-only accounts can't password-login.
            # Hash an unguessable random token so verify_password always fails.
            password_hash=hash_password(secrets.token_hex(32)),
            display_name=display_name or "New user",
            first_name=name_parts[0] if name_parts is not None else None,
            last_name=name_parts[1] if name_parts is not None else None,
        )
        self._state.users[user_id] = user
        return user

    def _upsert_device(self, user_id: str, device_id: str) -> DeviceRecord:
        existing = self._state.devices.get(device_id)
        if existing is not None and existing.user_id == user_id:
            return existing
        record = DeviceRecord(
            device_id=device_id or f"dev_phone_{secrets.token_hex(16)}",
            user_id=user_id,
            label="Phone client",
            platform="phone",
        )
        self._state.devices[record.device_id] = record
        return record

    def _next_user_id(self) -> str:
        for _ in range(8):
            candidate = f"u_phone_{secrets.token_hex(16)}"
            if candidate not in self._state.users:
                return candidate
        raise ServiceError(ErrorCode.UNKNOWN, "An account identifier could not be created. Try again.")

    def describe(self) -> str:
        return (
            f"phone OTP service ready (code_len={CODE_LENGTH}, ttl={CODE_TTL_SECONDS}s, "
            f"sender={self._sender.name})"
        )
