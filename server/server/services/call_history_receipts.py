"""Account-owned receipts for uncertain call-history deletion replies."""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


RECEIPT_TTL_MS = 7 * 24 * 60 * 60 * 1000
MAX_RECEIPTS_PER_ACCOUNT = 4096
FEATURE_KEY = "call_history_deletions"


@dataclass(slots=True)
class CallHistoryReceiptChange:
    previous: dict | None
    updated: dict


class CallHistoryReceipts:
    # The caller owns the call-signaling and account-settings locks throughout
    # lookup, mutation, durable save and rollback.
    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    @staticmethod
    def fingerprint(call_ids: list[str], for_everyone: bool) -> str:
        selection = {"call_ids": sorted(call_ids), "for_everyone": for_everyone}
        encoded = json.dumps(selection, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(encoded).hexdigest()

    def replayed(self, actor: str, request_id: str, fingerprint: str, now_ms: int) -> bool:
        entry = self._entries(actor).get(request_id)
        if not self._live(entry, now_ms):
            return False
        if entry["fingerprint"] != fingerprint:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "This deletion was already used for a different selection. Reload and try again.")
        return True

    def prepare(self, actor: str, request_id: str, fingerprint: str,
                now_ms: int) -> CallHistoryReceiptChange:
        previous = self._state.account_features.get(actor)
        entries = {key: value for key, value in self._entries(actor).items()
                   if self._live(value, now_ms)}
        if len(entries) >= MAX_RECEIPTS_PER_ACCOUNT:
            raise ServiceError(ErrorCode.RATE_LIMITED, "Too many recent call history deletions. Try again later.")
        entries[request_id] = {"fingerprint": fingerprint, "created_at_ms": now_ms}
        return CallHistoryReceiptChange(previous, {**(previous or {}), FEATURE_KEY: entries})

    def apply(self, actor: str, change: CallHistoryReceiptChange) -> None:
        self._state.account_features[actor] = change.updated

    def rollback(self, actor: str, change: CallHistoryReceiptChange) -> None:
        if change.previous is None:
            self._state.account_features.pop(actor, None)
        else:
            self._state.account_features[actor] = change.previous

    def _entries(self, actor: str) -> dict:
        entries = self._state.account_features.get(actor, {}).get(FEATURE_KEY, {})
        if not isinstance(entries, dict):
            raise ServiceError(ErrorCode.UNKNOWN, "Call history deletion receipts are unavailable.")
        return entries

    @staticmethod
    def _live(entry: object, now_ms: int) -> bool:
        return (isinstance(entry, dict) and isinstance(entry.get("fingerprint"), str)
                and len(entry["fingerprint"]) == 64 and type(entry.get("created_at_ms")) is int
                and now_ms - entry["created_at_ms"] < RECEIPT_TTL_MS)
