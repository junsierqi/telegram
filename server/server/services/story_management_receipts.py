"""Bounded account-owned receipts for uncertain Story management replies."""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


FEATURE_KEY = "story_management"
RECEIPT_TTL_MS = 7 * 24 * 60 * 60 * 1000
MAX_RECEIPTS_PER_ACCOUNT = 4096


@dataclass(slots=True)
class StoryManagementReceiptChange:
    previous: dict | None
    updated: dict


class StoryManagementReceipts:
    # The caller owns stories_lock, account_settings_lock and persistence_guard
    # through lookup, staging, durable save and rollback.
    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    @staticmethod
    def fingerprint(operation: str, story_ids: list[str]) -> str:
        intent = {"operation": operation, "story_ids": sorted(story_ids)}
        encoded = json.dumps(intent, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(encoded).hexdigest()

    def replayed(self, actor: str, request_id: str, fingerprint: str, now_ms: int) -> bool:
        entry = self._entries(actor).get(request_id)
        if not self._live(entry, now_ms):
            return False
        if entry["fingerprint"] != fingerprint:
            raise ServiceError(
                ErrorCode.INVALID_INPUT_PAYLOAD,
                "This request was already used for a different Story action. Reload and try again.",
            )
        return True

    def prepare(self, actor: str, request_id: str, fingerprint: str,
                now_ms: int) -> StoryManagementReceiptChange:
        entries = {key: entry for key, entry in self._entries(actor).items()
                   if self._live(entry, now_ms)}
        if len(entries) >= MAX_RECEIPTS_PER_ACCOUNT:
            raise ServiceError(ErrorCode.RATE_LIMITED, "Too many recent Story actions. Try again later.")
        entries[request_id] = {"fingerprint": fingerprint, "created_at_ms": now_ms}
        previous = self._state.account_features.get(actor)
        return StoryManagementReceiptChange(previous, {**(previous or {}), FEATURE_KEY: entries})

    def _entries(self, actor: str) -> dict:
        entries = self._state.account_features.get(actor, {}).get(FEATURE_KEY, {})
        if not isinstance(entries, dict):
            raise ServiceError(ErrorCode.UNKNOWN, "Story action receipts are unavailable.")
        return entries

    @staticmethod
    def _live(entry: object, now_ms: int) -> bool:
        return (isinstance(entry, dict) and isinstance(entry.get("fingerprint"), str)
                and len(entry["fingerprint"]) == 64 and type(entry.get("created_at_ms")) is int
                and now_ms - entry["created_at_ms"] < RECEIPT_TTL_MS)
