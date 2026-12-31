"""Redis hot-state cache bridge with pluggable transport (M111).

Mirrors the pattern established by M91's PushDispatchWorker:
- Default transport is `FakeRedisTransport`, an in-memory dict that satisfies
  the same surface (get / setex / delete) so tests and dev workflows don't
  need a real Redis.
- `RedisHttpTransport` implements the existing Upstash-shaped HTTP cache
  interface when endpoint/token are configured and dry_run=False. Default
  dry-run records operations without network access; missing real-mode
  credentials still raise the existing PA-011 error.

Cache targets covered by the bridge:
- Presence (per-user online/last_seen) — written on every PRESENCE_UPDATE
  fan-out; read by PresenceQueryService via a `from_cache` fast path.
- Session metadata (per session_id) is written on login and invalidated on
  revoke. It does not authenticate requests; durable state remains authoritative.

ServerApplication(redis_cache=bridge) wires the optional bridge into the existing
presence/auth services. Their best-effort wrappers preserve state fallback on
cache failures. No cache is required when the option is disabled.
"""
from __future__ import annotations

import base64
import binascii
import http.client
import json
import math
import logging
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from typing import Optional, Protocol


_LOG = logging.getLogger(__name__)


PRESENCE_TTL_SECONDS = 300
SESSION_TTL_SECONDS = 3600


class RedisTransport(Protocol):
    def get(self, key: str) -> Optional[bytes]: ...
    def setex(self, key: str, ttl_seconds: int, value: bytes) -> None: ...
    def delete(self, key: str) -> None: ...


class FakeRedisTransport:
    """In-memory transport with TTL semantics. Thread-safe."""

    def __init__(self, *, clock=time.monotonic) -> None:
        self._data: dict[str, tuple[float, bytes]] = {}
        self._lock = threading.Lock()
        self._clock = clock

    def get(self, key: str) -> Optional[bytes]:
        with self._lock:
            entry = self._data.get(key)
            if entry is None:
                return None
            expires_at, value = entry
            if expires_at <= self._clock():
                del self._data[key]
                return None
            return value

    def setex(self, key: str, ttl_seconds: int, value: bytes) -> None:
        with self._lock:
            self._data[key] = (self._clock() + ttl_seconds, value)

    def delete(self, key: str) -> None:
        with self._lock:
            self._data.pop(key, None)

    # Test helpers.

    def keys(self) -> list[str]:
        with self._lock:
            return list(self._data.keys())

    def clear(self) -> None:
        with self._lock:
            self._data.clear()


class _NoRedisRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, request, response, code, message, headers, new_url):
        return None


class RedisHttpTransport:
    """Optional Upstash-shaped HTTP cache transport.

    Dry-run records operations without I/O. Configured real mode uses bounded
    response reads and an inactivity timeout; service callers retain their
    existing best-effort fallback. The timeout is not a total request deadline.
    """

    def __init__(
        self,
        *,
        endpoint_url: str = "",
        token: str = "",
        dry_run: bool = True,
        timeout_seconds: float = 2.0,
        logger=_LOG,
    ) -> None:
        if not math.isfinite(timeout_seconds) or timeout_seconds <= 0:
            raise ValueError("Redis timeout must be finite and positive.")
        self.endpoint_url = endpoint_url
        self.token = token
        self.dry_run = dry_run
        self.timeout_seconds = timeout_seconds
        self._log = logger
        self._calls: list[tuple[str, str, int, int]] = []

    def _check(self, op: str, key: str) -> None:
        if not self.dry_run and (not self.endpoint_url or not self.token):
            raise PermissionError(
                "RedisHttpTransport requires PA-011 (endpoint + token); "
                "run with dry_run=True for now"
            )
        self._log.info("redis.%s dry_run=%s", op, self.dry_run)

    def _request(self, command: str, arguments: tuple[str, ...],
                 data: Optional[bytes] = None) -> object:
        endpoint = urllib.parse.urlsplit(self.endpoint_url)
        if (endpoint.scheme not in ("http", "https") or not endpoint.hostname
                or endpoint.username is not None or endpoint.password is not None
                or endpoint.query or endpoint.fragment):
            raise ValueError("Redis endpoint must be an HTTP(S) base URL without credentials or query.")
        suffix = "/".join(urllib.parse.quote(value, safe="") for value in (command, *arguments))
        request = urllib.request.Request(
            self.endpoint_url.rstrip("/") + "/" + suffix,
            data=data,
            headers={"Authorization": "Bearer " + self.token,
                     "Content-Type": "application/octet-stream", "Upstash-Encoding": "base64"},
            method="POST" if data is not None else "GET",
        )
        try:
            with urllib.request.build_opener(_NoRedisRedirect()).open(
                    request, timeout=self.timeout_seconds) as response:
                raw = response.read(1_048_577)
            if len(raw) > 1_048_576:
                raise ValueError("Oversized Redis response.")
            result = json.loads(raw)
        except (OSError, ValueError, http.client.HTTPException):
            raise RuntimeError("Redis HTTP " + command + " request failed.") from None
        if not isinstance(result, dict) or "error" in result or "result" not in result:
            raise RuntimeError("Redis HTTP " + command + " response is invalid.")
        return result["result"]

    def get(self, key: str) -> Optional[bytes]:
        self._check("get", key)
        self._calls.append(("get", key, 0, 0))
        if self.dry_run:
            return None
        result = self._request("GET", (key,))
        if result is None:
            return None
        if not isinstance(result, str):
            raise RuntimeError("Redis HTTP GET response is invalid.")
        try:
            return base64.b64decode(result, validate=True)
        except (ValueError, binascii.Error):
            raise RuntimeError("Redis HTTP GET response is invalid.") from None

    def setex(self, key: str, ttl_seconds: int, value: bytes) -> None:
        self._check("setex", key)
        self._calls.append(("setex", key, ttl_seconds, len(value)))
        if self.dry_run:
            return
        if type(ttl_seconds) is not int or ttl_seconds <= 0:
            raise ValueError("Redis TTL must be a positive integer.")
        if not isinstance(value, bytes):
            raise TypeError("Redis value must be bytes.")
        if self._request("SETEX", (key, str(ttl_seconds)), value) != "OK":
            raise RuntimeError("Redis HTTP SETEX response is invalid.")

    def delete(self, key: str) -> None:
        self._check("delete", key)
        self._calls.append(("delete", key, 0, 0))
        if self.dry_run:
            return
        result = self._request("DEL", (key,))
        if type(result) is not int or result < 0:
            raise RuntimeError("Redis HTTP DEL response is invalid.")

    @property
    def calls(self) -> list[tuple[str, str, int, int]]:
        return list(self._calls)


class RedisCacheBridge:
    def __init__(
        self,
        transport: Optional[RedisTransport] = None,
        *,
        presence_ttl: int = PRESENCE_TTL_SECONDS,
        session_ttl: int = SESSION_TTL_SECONDS,
        key_prefix: str = "tg:",
    ) -> None:
        self._transport: RedisTransport = transport or FakeRedisTransport()
        self._presence_ttl = presence_ttl
        self._session_ttl = session_ttl
        self._prefix = key_prefix

    @property
    def transport(self) -> RedisTransport:
        return self._transport

    # ---- presence ----

    def set_presence(
        self,
        user_id: str,
        *,
        online: bool,
        last_seen_at_ms: int,
        ttl_override: Optional[int] = None,
    ) -> None:
        """Cache a presence snapshot. `ttl_override` lets callers (e.g.
        PresenceService) align the cache TTL with their own staleness window
        instead of the bridge's broader default."""
        body = json.dumps({
            "user_id": user_id,
            "online": online,
            "last_seen_at_ms": last_seen_at_ms,
        }).encode("utf-8")
        ttl = ttl_override if ttl_override is not None else self._presence_ttl
        self._transport.setex(self._presence_key(user_id), ttl, body)

    def get_presence(self, user_id: str) -> Optional[dict]:
        record = self._read_record(self._presence_key(user_id), "user_id", user_id)
        if record is None:
            return None
        timestamp = record.get("last_seen_at_ms")
        if (type(record.get("online")) is not bool or type(timestamp) is not int
                or timestamp < 0 or timestamp > 9_223_372_036_854_775_807):
            return None
        return record

    def invalidate_presence(self, user_id: str) -> None:
        self._transport.delete(self._presence_key(user_id))

    # ---- session ----

    def set_session(
        self, session_id: str, *, user_id: str, device_id: str, last_seen_at: float
    ) -> None:
        body = json.dumps({
            "session_id": session_id,
            "user_id": user_id,
            "device_id": device_id,
            "last_seen_at": last_seen_at,
        }).encode("utf-8")
        self._transport.setex(self._session_key(session_id), self._session_ttl, body)

    def get_session(self, session_id: str) -> Optional[dict]:
        record = self._read_record(self._session_key(session_id), "session_id", session_id)
        if record is None:
            return None
        timestamp = record.get("last_seen_at")
        if (not isinstance(record.get("user_id"), str) or not record["user_id"]
                or not isinstance(record.get("device_id"), str) or not record["device_id"]
                or type(timestamp) not in (int, float) or timestamp < 0):
            return None
        try:
            if not math.isfinite(timestamp):
                return None
        except OverflowError:
            return None
        return record

    def invalidate_session(self, session_id: str) -> None:
        self._transport.delete(self._session_key(session_id))

    # ---- internals ----

    def _read_record(self, key: str, identity_field: str, identity: str) -> Optional[dict]:
        raw = self._transport.get(key)
        if raw is None:
            return None
        try:
            record = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return None
        if not isinstance(record, dict) or record.get(identity_field) != identity:
            return None
        return record

    def _presence_key(self, user_id: str) -> str:
        return f"{self._prefix}presence:{user_id}"

    def _session_key(self, session_id: str) -> str:
        return f"{self._prefix}session:{session_id}"
