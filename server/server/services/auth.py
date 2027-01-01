from __future__ import annotations

import re
import secrets
import threading
import time
from contextlib import AbstractContextManager, nullcontext
from dataclasses import replace
from typing import Callable, Optional, TYPE_CHECKING

from ..crypto import hash_password, verify_password
from ..protocol import ErrorCode, ServiceError
from ..profile_names import profile_full_name
from ..state import DeviceRecord, InMemoryState, SessionRecord, UserRecord
from .email_registration import canonical_email
from .two_fa import verify_totp

if TYPE_CHECKING:
    from ..redis_cache import RedisCacheBridge


USERNAME_PATTERN = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]{2,31}$")
PROFILE_USERNAME_PATTERN = re.compile(r"[a-z][a-z0-9_]{4,31}", re.ASCII)
MIN_PASSWORD_LENGTH = 8
SESSION_ENTROPY_BYTES = 32
LEGACY_SESSION_ID = re.compile(r"sess_[0-9]+")

# Cap the auth-cache TTL even when the operator hasn't configured an explicit
# session_ttl_seconds (which defaults to 0 = "no expiry"). Without a cap the
# cached entry would survive forever and miss touch-driven last_seen updates
# on other replicas; 60s gives a small but bounded staleness window.
_DEFAULT_AUTH_CACHE_TTL_SECONDS = 60


def new_session_id(state: InMemoryState) -> str:
    # Bearer credentials must be unpredictable and opaque to clients.
    # Keep a format marker so old counter credentials can be rejected.
    for _ in range(8):
        try:
            candidate = "sess_v2_" + secrets.token_urlsafe(SESSION_ENTROPY_BYTES)
        except Exception:
            raise ServiceError(ErrorCode.UNKNOWN, "A secure session could not be created. Try again.") from None
        if candidate not in state.sessions:
            return candidate
    raise ServiceError(ErrorCode.UNKNOWN, "A secure session could not be created. Try again.")

def require_second_factor(user: UserRecord, code: str, now: float) -> None:
    factor_secret = user.two_fa_secret
    if factor_secret:
        if not code:
            raise ServiceError(ErrorCode.TWO_FA_REQUIRED)
        if not verify_totp(factor_secret, code, at=now):
            raise ServiceError(ErrorCode.INVALID_TWO_FA_CODE)


class AuthService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
        session_ttl_seconds: float = 0.0,
        redis_cache: "Optional[RedisCacheBridge]" = None,
    ) -> None:
        self._state = state
        self._clock = clock or time.time
        self._session_ttl_seconds = max(0.0, float(session_ttl_seconds))
        self._user_counter = self._next_user_counter()
        self._credentials_lock = threading.Lock()
        # Optional write-through cache for issued sessions and presence touches.
        self._cache = redis_cache

    def bind_redis_cache(self, cache: "Optional[RedisCacheBridge]") -> None:
        self._cache = cache

    @property
    def _cache_ttl_seconds(self) -> int:
        if self._session_ttl_seconds > 0:
            return max(1, int(self._session_ttl_seconds))
        return _DEFAULT_AUTH_CACHE_TTL_SECONDS

    def _new_session_id(self) -> str:
        return new_session_id(self._state)

    def _next_user_counter(self) -> int:
        highest = 0
        for user_id in self._state.users:
            if not user_id.startswith("u_auto_"):
                continue
            try:
                highest = max(highest, int(user_id.removeprefix("u_auto_")))
            except ValueError:
                continue
        return highest + 1

    def describe(self) -> str:
        return "auth service ready for credential validation, token issue and trusted devices"

    def login(self, username: str, password: str, device_id: str, *, two_fa_code: str = "") -> dict[str, str]:
        with self._credentials_lock:
            return self._login(username, password, device_id, two_fa_code)

    def _login(self, username: str, password: str, device_id: str, two_fa_code: str) -> dict[str, str]:
        if not isinstance(username, str) or not username or not isinstance(password, str):
            raise ServiceError(ErrorCode.INVALID_CREDENTIALS)
        by_email = "@" in username
        if by_email:
            try:
                username = canonical_email(username)
            except ServiceError:
                raise ServiceError(ErrorCode.INVALID_CREDENTIALS) from None
        for user in self._state.users.values():
            identifier = user.email if by_email else user.login_username
            if identifier != username:
                continue
            if not verify_password(password, user.password_hash):
                raise ServiceError(ErrorCode.INVALID_CREDENTIALS)
            # Finish authentication before issuing a credential or writing any
            # device/session/cache state. A later memory-only rollback cannot
            # undo a persisted session or an auth-cache entry.
            require_second_factor(user, two_fa_code, self._clock())
            existing_device = self._state.devices.get(device_id)
            if existing_device is not None and existing_device.user_id != user.user_id:
                raise ServiceError(ErrorCode.DEVICE_ID_TAKEN)
            session_id = self._new_session_id()
            with self._state.persistence_guard():
                reactivating = existing_device is not None and not existing_device.active
                if existing_device is None:
                    self._state.devices[device_id] = DeviceRecord(
                        device_id=device_id,
                        user_id=user.user_id,
                        label=device_id,
                        platform="unknown",
                    )
                elif reactivating:
                    existing_device.active = True

                now = self._clock()
                self._state.sessions[session_id] = SessionRecord(
                    session_id=session_id,
                    user_id=user.user_id,
                    device_id=device_id,
                    last_seen_at=now,
                )
                try:
                    if existing_device is None or reactivating:
                        self._state.save_runtime_state()
                    else:
                        self._state.persist_session(self._state.sessions[session_id])
                except Exception:
                    self._state.sessions.pop(session_id, None)
                    if existing_device is None:
                        self._state.devices.pop(device_id, None)
                    elif reactivating:
                        existing_device.active = False
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the sign-in session. Try again.") from None
            self._write_session_cache(session_id, user.user_id, device_id, now)
            return {
                "session_id": session_id,
                "user_id": user.user_id,
                "display_name": user.display_name,
                "device_id": device_id,
            }

        raise ServiceError(ErrorCode.INVALID_CREDENTIALS)

    def register(
        self,
        *,
        username: str,
        password: str,
        display_name: str,
        device_id: str,
        device_label: str = "",
        platform: str = "unknown",
        verified_email: str = "",
    ) -> dict[str, str]:
        if not verified_email and (not isinstance(username, str) or not USERNAME_PATTERN.fullmatch(username)):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        if not isinstance(password, str) or len(password) < MIN_PASSWORD_LENGTH:
            raise ServiceError(ErrorCode.WEAK_PASSWORD)
        if not isinstance(display_name, str) or not isinstance(device_id, str):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        display_name = display_name.strip()
        if not display_name or len(display_name) > 64:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        if not device_id.strip():
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)

        with self._credentials_lock:
            for existing in self._state.users.values():
                if verified_email and existing.email == verified_email:
                    raise ServiceError(ErrorCode.EMAIL_TAKEN)
                if not verified_email and username.casefold() in (existing.login_username.casefold(), existing.public_username.casefold()):
                    raise ServiceError(ErrorCode.USERNAME_TAKEN)
            if device_id in self._state.devices:
                raise ServiceError(ErrorCode.DEVICE_ID_TAKEN)

            with self._state.persistence_guard():
                session_id = self._new_session_id()
                user_id = f"u_auto_{self._user_counter}"
                self._user_counter += 1
                self._state.users[user_id] = UserRecord(
                    user_id=user_id,
                    username=f"email:{user_id}" if verified_email else username,
                    password_hash=hash_password(password),
                    display_name=display_name,
                    email=verified_email,
                )
                self._state.devices[device_id] = DeviceRecord(
                    device_id=device_id,
                    user_id=user_id,
                    label=device_label or ("Desktop" if verified_email else username),
                    platform=platform,
                )

                now = self._clock()
                self._state.sessions[session_id] = SessionRecord(
                    session_id=session_id,
                    user_id=user_id,
                    device_id=device_id,
                    last_seen_at=now,
                )
                try:
                    self._state.save_runtime_state()
                except Exception:
                    self._state.sessions.pop(session_id, None)
                    self._state.devices.pop(device_id, None)
                    self._state.users.pop(user_id, None)
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the account. Try again.") from None
            self._write_session_cache(session_id, user_id, device_id, now)
            return {
                "session_id": session_id,
                "user_id": user_id,
                "display_name": display_name,
                "device_id": device_id,
            }

    def reset_verified_email_password(self, user_id: str, address: str, password: str, two_fa_code: str) -> list[str]:
        """Called after the dispatcher verifies a single-purpose email challenge."""
        if not isinstance(password, str) or len(password) < MIN_PASSWORD_LENGTH:
            raise ServiceError(ErrorCode.WEAK_PASSWORD)
        with self._credentials_lock:
            user = self._state.users.get(user_id)
            if user is None or user.email != address:
                raise ServiceError(ErrorCode.INVALID_EMAIL_CODE)
            require_second_factor(user, two_fa_code, self._clock())
            new_hash = hash_password(password)
            with self._state.persistence_guard():
                old_hash = user.password_hash
                sessions = {record.session_id: record for record in self._state.sessions_for_user(user.user_id)}
                user.password_hash = new_hash
                for session_id in sessions:
                    self._state.sessions.pop(session_id, None)
                try:
                    self._state.save_runtime_state()
                except Exception:
                    user.password_hash = old_hash
                    self._state.sessions.update(sessions)
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the new password. Try again.") from None
            return list(sessions)

    def update_verified_email(self, user_id: str, address: str, password: str, two_fa_code: str) -> None:
        with self._credentials_lock:
            user = self._state.users.get(user_id)
            if user is None or not isinstance(password, str) or not verify_password(password, user.password_hash):
                raise ServiceError(ErrorCode.INVALID_CREDENTIALS)
            require_second_factor(user, two_fa_code, self._clock())
            if any(other.user_id != user_id and other.email == address for other in self._state.users.values()):
                raise ServiceError(ErrorCode.EMAIL_TAKEN)
            with self._state.persistence_guard():
                previous = user.email
                user.email = address
                try:
                    self._state.save_runtime_state()
                except Exception:
                    user.email = previous
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the new email. Try again.") from None

    def update_display_name(
        self,
        user_id: str,
        display_name: str,
        *,
        related_update: AbstractContextManager[Callable[[], None]] | None = None,
    ) -> UserRecord:
        if not isinstance(display_name, str) or not 1 <= len(display_name.strip()) <= 64:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        return self._update_profile_name(
            user_id, display_name.strip(), None, related_update=related_update,
        )

    def update_name_parts(
        self,
        user_id: str,
        first_name: str,
        last_name: str,
        *,
        related_update: AbstractContextManager[Callable[[], None]] | None = None,
        max_full_name: int = 129,
    ) -> UserRecord:
        try:
            name = profile_full_name(first_name, last_name)
        except ValueError:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD) from None
        if len(name) > max_full_name:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        return self._update_profile_name(
            user_id, name, (first_name, last_name), related_update=related_update,
        )

    def _update_profile_name(
        self,
        user_id: str,
        name: str,
        parts: tuple[str, str] | None,
        *,
        related_update: AbstractContextManager[Callable[[], None]] | None,
    ) -> UserRecord:
        with self._credentials_lock, (
            related_update if related_update is not None else nullcontext(None)
        ) as mark_related, self._state.persistence_guard():
            user = self._state.users.get(user_id)
            if user is None:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            previous = (user.display_name, user.first_name, user.last_name)
            # A legacy no-op cannot discard known boundaries.
            if parts is None and user.display_name == name:
                return replace(user)
            first_name, last_name = parts if parts is not None else (None, None)
            if previous == (name, first_name, last_name):
                return replace(user)
            previous_public_name = user.public_display_name
            user.display_name, user.first_name, user.last_name = name, first_name, last_name
            try:
                if mark_related is not None and user.public_display_name != previous_public_name:
                    mark_related()
                self._state.save_runtime_state()
            except Exception:
                user.display_name, user.first_name, user.last_name = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your name. Try again.") from None
            return replace(user)

    def profile_bio_limit(self, user_id: str) -> int:
        return 140 if self._state.account_features.get(user_id, {}).get("premium") is True else 70

    def update_profile_bio(
        self,
        user_id: str,
        bio: str,
        *,
        related_update: AbstractContextManager[None] | None = None,
    ) -> UserRecord:
        if not isinstance(bio, str):
            raise ServiceError(ErrorCode.INVALID_PROFILE_BIO)
        bio = bio.replace("\r\n", " ").replace("\r", " ").replace("\n", " ").strip()
        with self._credentials_lock, (
            related_update if related_update is not None else nullcontext()
        ), self._state.persistence_guard():
            if len(bio) > self.profile_bio_limit(user_id) or "\x00" in bio:
                raise ServiceError(ErrorCode.INVALID_PROFILE_BIO)
            user = self._state.users[user_id]
            previous = user.bio
            if previous == bio:
                return replace(user)
            user.bio = bio
            try:
                self._state.save_runtime_state()
            except Exception:
                user.bio = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your bio. Try again.") from None
            return replace(user)

    def _available_profile_username(self, user_id: str, requested: str) -> str:
        if not isinstance(requested, str) or not requested.isascii():
            raise ServiceError(ErrorCode.INVALID_PROFILE_USERNAME)
        value = requested.strip()
        if not value:
            return ""
        value = value.removeprefix("@").lower()
        if not PROFILE_USERNAME_PATTERN.fullmatch(value):
            raise ServiceError(ErrorCode.INVALID_PROFILE_USERNAME)
        if any(user.user_id != user_id and value in (user.public_username.casefold(), user.login_username.casefold())
               for user in self._state.users.values()):
            raise ServiceError(ErrorCode.USERNAME_TAKEN)
        return value

    def check_profile_username(self, user_id: str, requested: str) -> str:
        with self._credentials_lock:
            return self._available_profile_username(user_id, requested)

    def update_profile_username(
        self,
        user_id: str,
        requested: str,
        *,
        related_update: AbstractContextManager[None] | None = None,
    ) -> UserRecord:
        with self._credentials_lock, (
            related_update if related_update is not None else nullcontext()
        ), self._state.persistence_guard():
            value = self._available_profile_username(user_id, requested)
            user = self._state.users[user_id]
            if user.public_username == value:
                return user
            previous = user.profile_username
            user.profile_username = value
            try:
                self._state.save_runtime_state()
            except Exception:
                user.profile_username = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the username. Try again.") from None
            return user

    def session_info(self, session_id: str) -> dict[str, str]:
        """Inspect only the authenticated credential, using authoritative identities."""
        with self._credentials_lock:
            session = self.resolve_session(session_id)
            user = self._state.users.get(session.user_id)
            device = self._state.devices.get(session.device_id)
            if (user is None or device is None or not device.active
                    or device.user_id != session.user_id):
                raise ServiceError(ErrorCode.INVALID_SESSION)
            return {
                "session_id": session.session_id,
                "user_id": session.user_id,
                "display_name": user.public_display_name,
                "device_id": session.device_id,
                "identifier": user.email or user.login_username,
            }

    def end_session(self, session_id: str) -> None:
        """End only this credential; retain the device and its other sessions."""
        with self._credentials_lock, self._state.persistence_guard():
            session = self.resolve_session(session_id)
            self._state.sessions.pop(session_id)
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.sessions[session_id] = session
                raise ServiceError(ErrorCode.UNKNOWN, "Could not end this session. Try again.") from None
            self.invalidate_session_cache(session_id)

    def resolve_session(self, session_id: str) -> SessionRecord:
        # Numeric legacy IDs are guessable, including persisted or cached IDs.
        # Refuse them before resolving persisted sessions.
        if not isinstance(session_id, str) or not session_id or LEGACY_SESSION_ID.fullmatch(session_id):
            raise ServiceError(ErrorCode.INVALID_SESSION)
        # The local session registry is authoritative for this service
        # process. Cached presence or session data cannot restore a revocation.
        session = self._state.sessions.get(session_id)
        if session is None:
            self.invalidate_session_cache(session_id)
            raise ServiceError(ErrorCode.INVALID_SESSION)
        if self._session_ttl_seconds > 0 and self._clock() - session.last_seen_at > self._session_ttl_seconds:
            self._evict_session(session_id)
            raise ServiceError(ErrorCode.INVALID_SESSION)
        return session

    # ---- M117 cache helpers ----

    def refresh_session_cache(self, session_id: str, *, last_seen_at: float) -> None:
        """Hook for PresenceService.touch (and any other writer that bumps
        last_seen_at on the live SessionRecord) to keep the auth cache in
        sync. No-op if no cache is bound or the session is unknown.
        """
        session = self._state.sessions.get(session_id)
        if session is None:
            return
        self._write_session_cache(
            session.session_id, session.user_id, session.device_id, last_seen_at
        )

    def _write_session_cache(
        self, session_id: str, user_id: str, device_id: str, last_seen_at: float
    ) -> None:
        if self._cache is None:
            return
        try:
            self._cache.set_session(
                session_id,
                user_id=user_id,
                device_id=device_id,
                last_seen_at=last_seen_at,
            )
        except Exception:
            pass

    def invalidate_session_cache(self, session_id: str) -> None:
        if self._cache is None:
            return
        try:
            self._cache.invalidate_session(session_id)
        except Exception:
            pass

    def _evict_session(self, session_id: str) -> None:
        """Drop both the in-memory session and its cached entry. Used by the
        TTL expiry path so the next call sees a clean miss and the user is
        forced to re-authenticate."""
        self._state.sessions.pop(session_id, None)
        self._state.save_runtime_state()
        self.invalidate_session_cache(session_id)
