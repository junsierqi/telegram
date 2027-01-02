from __future__ import annotations

import time
from typing import Callable, Optional, TYPE_CHECKING

from ..protocol import DeviceDescriptor, PresenceUserStatus
from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState
from .people_privacy import PresencePrivacy

if TYPE_CHECKING:
    from ..redis_cache import RedisCacheBridge


DEFAULT_TTL_SECONDS = 30.0
DAY_MS = 24 * 60 * 60 * 1000


class PresenceService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
        ttl_seconds: float = DEFAULT_TTL_SECONDS,
        transition_handler: Callable[[str, bool], None] | None = None,
        redis_cache: "Optional[RedisCacheBridge]" = None,
    ) -> None:
        self._state = state
        self.privacy = PresencePrivacy(state)
        self._clock = clock or time.time
        self._ttl = float(ttl_seconds)
        # Optional: app wires a callback that fans out PRESENCE_UPDATE.
        # Receives (user_id, online). Called only when state actually flips.
        self._transition_handler = transition_handler
        # M116: optional hot-state cache. When set, is_user_online /
        # last_seen_ms / query_users hit the cache before scanning state, and
        # writes (touch / transitions / device revoke) refresh or invalidate
        # the cached entry. Without it, behaviour is identical to pre-M116.
        self._cache = redis_cache
        # Cache TTL is bounded by the presence TTL — past that, the cached
        # "online" answer would be wrong because the underlying session has
        # already gone stale.
        self._cache_ttl_seconds = max(1, int(self._ttl))

    def set_transition_handler(self, handler: Callable[[str, bool], None] | None) -> None:
        self._transition_handler = handler

    def bind_redis_cache(self, cache: "Optional[RedisCacheBridge]") -> None:
        self._cache = cache

    @property
    def ttl_seconds(self) -> float:
        return self._ttl

    def describe(self) -> str:
        return (
            f"presence service ready for heartbeat processing (ttl={self._ttl:.0f}s), "
            "online state and active device tracking"
        )

    def touch(self, session_id: str) -> float:
        """Record a fresh last_seen_at for a session. Returns the timestamp written.

        No-ops silently for unknown session_ids — the dispatcher already rejects
        those before reaching us with SESSION_ACTOR_MISMATCH / INVALID_SESSION.

        If this touch flips the user's online state from offline to online (i.e.
        every OTHER session of theirs had gone stale), notifies any wired
        transition_handler so the app can fan out PRESENCE_UPDATE.
        """
        with self._state.persistence_guard():
            session = self._state.sessions.get(session_id)
            now = self._clock()
            if session is None:
                return now
            was_online = (now - session.last_seen_at <= self._ttl
                          or self._is_user_online_excluding(session.user_id, session_id))
            previous_timestamp = session.last_seen_at
            session.last_seen_at = now
            try:
                self._state.save_runtime_state()
            except Exception:
                session.last_seen_at = previous_timestamp
                raise
        # M116: keep the cache in sync so the next query gets the fresh
        # last_seen without a state scan.
        self._write_cache(session.user_id, online=True, last_seen_at_ms=int(now * 1000))
        if not was_online and self._transition_handler is not None:
            # User had no other fresh session before this touch; they just
            # transitioned offline -> online.
            self._transition_handler(session.user_id, True)
        return now

    def _is_user_online_excluding(self, user_id: str, exclude_session_id: str) -> bool:
        now = self._clock()
        for sid, session in self._state.sessions.items():
            if sid == exclude_session_id:
                continue
            if session.user_id != user_id:
                continue
            if (now - session.last_seen_at) <= self._ttl:
                return True
        return False

    def notify_session_started(self, session_id: str) -> None:
        """Hook for AuthService.login / register: a brand-new session was just
        created with a fresh last_seen_at. Fire an offline -> online transition
        push if this is the user's first fresh session.
        """
        session = self._state.sessions.get(session_id)
        if session is None:
            return
        # M116: refresh cache with the new session's last_seen so subsequent
        # presence reads don't hit a stale "offline" entry.
        self._write_cache(
            session.user_id,
            online=True,
            last_seen_at_ms=int(session.last_seen_at * 1000),
        )
        if self._transition_handler is None:
            return
        if not self._is_user_online_excluding(session.user_id, session_id):
            self._transition_handler(session.user_id, True)

    def is_session_fresh(self, session_id: str) -> bool:
        session = self._state.sessions.get(session_id)
        if session is None:
            return False
        return (self._clock() - session.last_seen_at) <= self._ttl

    def is_device_online(self, device_id: str) -> bool:
        now = self._clock()
        for session in self._state.sessions.values():
            if session.device_id != device_id:
                continue
            if (now - session.last_seen_at) <= self._ttl:
                return True
        return False

    def is_user_online(self, user_id: str) -> bool:
        return self._resolve_user_presence(user_id)[0]

    def last_seen_ms(self, user_id: str) -> int:
        """Highest last_seen_at across the user's sessions, in milliseconds.

        Returns 0 if the user has no sessions at all.
        """
        return self._resolve_user_presence(user_id)[1]

    def _resolve_user_presence(self, user_id: str) -> tuple[bool, int]:
        """Single source of truth: returns (online, last_seen_at_ms).

        Cache fast path (M116): try the bound RedisCacheBridge first; on miss
        compute from state.sessions and write back. The cache TTL is bounded
        by the presence TTL so the cached "online" answer can't outlive the
        underlying session-staleness window.
        """
        if self._cache is not None:
            try:
                cached = self._cache.get_presence(user_id)
            except Exception:
                # Best-effort hot state. A transport failure must fall back
                # to a state scan rather than break the dispatch path.
                cached = None
            if cached is not None:
                return bool(cached.get("online", False)), int(cached.get("last_seen_at_ms", 0))
        now = self._clock()
        latest = 0.0
        online = False
        for session in self._state.sessions.values():
            if session.user_id != user_id:
                continue
            if session.last_seen_at > latest:
                latest = session.last_seen_at
            if (now - session.last_seen_at) <= self._ttl:
                online = True
        last_seen_at_ms = int(latest * 1000)
        self._write_cache(user_id, online=online, last_seen_at_ms=last_seen_at_ms)
        return online, last_seen_at_ms

    def _write_cache(self, user_id: str, *, online: bool, last_seen_at_ms: int) -> None:
        if self._cache is None:
            return
        try:
            self._cache.set_presence(
                user_id,
                online=online,
                last_seen_at_ms=last_seen_at_ms,
                ttl_override=self._cache_ttl_seconds,
            )
        except Exception:
            # The cache is best-effort hot state. A transport hiccup must not
            # break the dispatch path that called us.
            pass

    def _invalidate_cache(self, user_id: str) -> None:
        if self._cache is None:
            return
        try:
            self._cache.invalidate_presence(user_id)
        except Exception:
            pass

    def list_devices(self, user_id: str) -> list[DeviceDescriptor]:
        devices: list[DeviceDescriptor] = []
        for device in self._state.devices.values():
            if device.user_id != user_id:
                continue
            devices.append(
                DeviceDescriptor(
                    device_id=device.device_id,
                    label=device.label,
                    platform=device.platform,
                    trusted=device.trusted,
                    active=self.is_device_online(device.device_id),
                )
            )
        return devices

    def revoke_device(self, user_id: str, current_session_id: str, device_id: str) -> list[DeviceDescriptor]:
        # Call grants and expiration must observe the committed revocation or
        # its rollback, never the temporary removal while storage is writing.
        with self._state.calls_lock:
            return self._revoke_device(user_id, current_session_id, device_id)

    def _revoke_device(self, user_id: str, current_session_id: str, device_id: str) -> list[DeviceDescriptor]:
        with self._state.persistence_guard():
            device = self._state.devices.get(device_id)
            if device is None or device.user_id != user_id:
                raise ServiceError(ErrorCode.UNKNOWN_REQUESTER_DEVICE)
            current_session = self._state.sessions.get(current_session_id)
            if current_session is not None and current_session.device_id == device_id:
                raise ServiceError(ErrorCode.DEVICE_ACTION_DENIED)
            was_online = self.is_user_online(user_id)
            sessions, tokens, active = self._state.sessions, self._state.push_tokens, device.active
            self._state.sessions = {
                sid: session
                for sid, session in self._state.sessions.items()
                if not (session.user_id == user_id and session.device_id == device_id)
            }
            device.active = False
            self._state.push_tokens = [
                token for token in self._state.push_tokens
                if (token.user_id, token.device_id) != (user_id, device_id)
            ]
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.sessions = sessions
                self._state.push_tokens = tokens
                device.active = active
                raise ServiceError(ErrorCode.UNKNOWN, "Could not revoke this device. Try again.") from None
        # M116: drop the cached entry so the next read recomputes against the
        # newly trimmed sessions table.
        self._invalidate_cache(user_id)
        if was_online and not self.is_user_online(user_id) and self._transition_handler is not None:
            # Removing the device's sessions just dropped the user offline.
            self._transition_handler(user_id, False)
        return self.list_devices(user_id)

    def update_trust(self, user_id: str, device_id: str, trusted: bool) -> list[DeviceDescriptor]:
        with self._state.persistence_guard():
            device = self._state.devices.get(device_id)
            if device is None or device.user_id != user_id:
                raise ServiceError(ErrorCode.UNKNOWN_REQUESTER_DEVICE)
            previous = device.trusted
            device.trusted = bool(trusted)
            try:
                self._state.save_runtime_state()
            except Exception:
                device.trusted = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not update device trust. Try again.") from None
        return self.list_devices(user_id)

    def status_for(self, user_id: str, viewer: str | None = None) -> PresenceUserStatus:
        if viewer is not None and not self.privacy.visible(user_id, viewer):
            approximate = "long_ago"
            if not self.privacy.blocked_pair(user_id, viewer):
                last_seen = self.last_seen_ms(user_id)
                if last_seen > 0:
                    elapsed = self.now_ms() - last_seen
                    if elapsed < 3 * DAY_MS:
                        approximate = "recently"
                    elif elapsed < 7 * DAY_MS:
                        approximate = "week"
                    elif elapsed < 30 * DAY_MS:
                        approximate = "month"
            return PresenceUserStatus(user_id=user_id, online=False, last_seen_at_ms=0, approximate=approximate)
        online, last_seen = self._resolve_user_presence(user_id)
        return PresenceUserStatus(user_id=user_id, online=online, last_seen_at_ms=last_seen)

    def query_users(self, user_ids: list[str], viewer: str | None = None) -> list[PresenceUserStatus]:
        return [self.status_for(user_id, viewer) for user_id in user_ids]

    def now_ms(self) -> int:
        return int(self._clock() * 1000)
