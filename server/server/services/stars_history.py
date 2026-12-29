"""Authenticated-owner projections of existing durable Stars history records."""

from __future__ import annotations

import base64
import binascii
import json
from urllib.parse import urlsplit
from uuid import uuid4

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


MAX_REVISION = (1 << 53) - 1
MAX_DATE_MS = 253402300799999
STATUSES = frozenset({"complete", "pending", "failed", "refunded"})
KINDS = frozenset({"top_up", "gift", "purchase", "refund", "other"})
ORIGINS = frozenset({
    "peer", "app_store", "play_market", "fragment", "premium_bot", "ads", "api", "other",
})
FILTERS = frozenset({"all", "incoming", "outgoing"})


def unavailable() -> ServiceError:
    return ServiceError(ErrorCode.STARS_HISTORY_UNAVAILABLE, "Transaction history is unavailable.")


def text(value: object, maximum: int, *, required: bool = False, multiline: bool = False) -> str:
    if not isinstance(value, str) or required and not value:
        raise unavailable()
    try:
        units = len(value.encode("utf-16-le")) // 2
    except UnicodeError:
        raise unavailable() from None
    if units > maximum or any(ord(char) < 32 and not (
        multiline and char in "\t\r\n"
    ) for char in value):
        raise unavailable()
    return value


def integer(value: object, minimum: int, maximum: int) -> int:
    if type(value) is not int or not minimum <= value <= maximum:
        raise unavailable()
    return value


def flag(value: object) -> bool:
    if type(value) is not bool:
        raise unavailable()
    return value


def entry(value: object) -> dict:
    if not isinstance(value, dict):
        raise unavailable()
    whole = integer(value.get("whole"), -(1 << 63), (1 << 63) - 1)
    nano = integer(value.get("nano"), 0, 999999999)
    incoming = flag(value.get("incoming"))
    if whole < 0 and incoming or (whole > 0 or whole == 0 and nano > 0) and not incoming:
        raise unavailable()
    status = value.get("status", "complete")
    kind = value.get("kind", "other")
    origin = value.get("origin", "other")
    if (not isinstance(status, str) or status not in STATUSES
            or not isinstance(kind, str) or kind not in KINDS
            or not isinstance(origin, str) or origin not in ORIGINS):
        raise unavailable()
    success_url = text(value.get("success_url", ""), 4096)
    if success_url:
        try:
            url = urlsplit(success_url)
            if (url.scheme != "https" or not url.hostname
                    or url.username is not None or url.password is not None):
                raise unavailable()
        except ValueError:
            raise unavailable() from None
    success_date = value.get("success_at_ms")
    if success_date is not None:
        success_date = integer(success_date, 0, MAX_DATE_MS)
    return {
        "id": text(value.get("id"), 512, required=True),
        "peer_id": text(value.get("peer_id", ""), 256),
        "transaction_id": text(value.get("transaction_id", ""), 1024),
        "title": text(value.get("title", ""), 512),
        "description": text(value.get("description", ""), 4096, multiline=True),
        "peer_name": text(value.get("peer_name", ""), 256),
        # The existing portable JSON tree uses doubles. Preserve 64-bit signed
        # integer amounts with a canonical decimal string on this new wire path.
        "whole": str(whole),
        "nano": nano,
        "incoming": incoming,
        "can_copy_id": flag(value.get("can_copy_id", True)),
        "status": status,
        "kind": kind,
        "origin": origin,
        "created_at_ms": integer(value.get("created_at_ms"), 0, MAX_DATE_MS),
        "success_at_ms": success_date,
        "success_url": success_url,
    }


class StarsHistoryService:
    """Read existing service-owned records; no payment ingestion or balance writes."""

    def __init__(self, state: InMemoryState) -> None:
        self._state = state
        # This public paging namespace is not an authorization token. Account
        # authorization always comes from the existing authenticated dispatcher.
        self._instance = uuid4().hex

    def _snapshot(self, actor: str) -> tuple[int, list[dict]]:
        if actor not in self._state.users:
            raise ServiceError(ErrorCode.INVALID_SESSION)
        features = self._state.account_features.get(actor, {})
        stored = features.get("stars_history")
        if stored is None:
            return 1, []
        if not isinstance(stored, dict) or not isinstance(stored.get("entries"), list):
            raise unavailable()
        revision = integer(stored.get("revision"), 1, MAX_REVISION)
        rows = [entry(value) for value in stored["entries"]]
        if len({row["id"] for row in rows}) != len(rows):
            raise unavailable()
        rows.sort(key=lambda row: (row["created_at_ms"], row["id"]), reverse=True)
        return revision, rows

    def history(self, actor: str, filter_name: object = "all", cursor: object = "",
                limit: object = 50) -> dict:
        if (not isinstance(filter_name, str) or filter_name not in FILTERS
                or not isinstance(cursor, str) or len(cursor) > 1024
                or type(limit) is not int or not 1 <= limit <= 100):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock:
            revision, rows = self._snapshot(actor)
            scope = self._instance + ":" + actor
            filtered = [row for row in rows if filter_name == "all"
                        or row["incoming"] == (filter_name == "incoming")]
            offset = 0
            if cursor:
                try:
                    decoded = base64.b64decode(
                        cursor + "=" * (-len(cursor) % 4), altchars=b"-_", validate=True,
                    )
                    position = json.loads(decoded)
                    if (not isinstance(position, list) or len(position) != 5
                            or type(position[2]) is not int
                            or position[:4] != [actor, scope, revision, filter_name]
                            or type(position[4]) is not int
                            or not 0 < position[4] < len(filtered)):
                        raise ValueError("Expired Stars history cursor")
                    offset = position[4]
                except (ValueError, TypeError, UnicodeError, binascii.Error):
                    raise ServiceError(
                        ErrorCode.STARS_HISTORY_CURSOR_EXPIRED,
                        "Transaction history changed. Reload to continue.",
                    ) from None
            page = filtered[offset:offset + limit]
            end = offset + len(page)
            next_cursor = ""
            if end < len(filtered):
                position = json.dumps([actor, scope, revision, filter_name, end],
                                      separators=(",", ":")).encode("utf-8")
                next_cursor = base64.urlsafe_b64encode(position).decode("ascii").rstrip("=")
            return {
                "user_id": actor, "account_scope": scope, "revision": revision,
                "filter": filter_name, "entries": page, "next_cursor": next_cursor,
                "all_loaded": end == len(filtered),
                "has_incoming": any(row["incoming"] for row in rows),
                "has_outgoing": any(not row["incoming"] for row in rows),
            }

    def receipt(self, actor: str, identifier: object) -> dict:
        try:
            identifier = text(identifier, 512, required=True)
        except ServiceError:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD) from None
        with self._state.account_settings_lock:
            revision, rows = self._snapshot(actor)
            return {
                "user_id": actor, "account_scope": self._instance + ":" + actor,
                "revision": revision, "id": identifier,
                "entry": next((row for row in rows if row["id"] == identifier), None),
            }
