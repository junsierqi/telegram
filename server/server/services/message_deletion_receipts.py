"""Bounded account-owned receipts for atomic ordinary-message deletions."""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


FEATURE_KEY = "message_deletions"
RECEIPT_TTL_MS = 7 * 24 * 60 * 60 * 1000
MAX_RECEIPTS_PER_ACCOUNT = 4096


@dataclass(slots=True)
class MessageDeletionReceiptChange:
    previous: dict | None
    updated: dict


class MessageDeletionReceipts:
    # The caller owns account_settings_lock and persistence_guard throughout
    # receipt lookup, message mutation, durable save and rollback.
    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    @staticmethod
    def fingerprint(conversation_id: str, message_ids: list[str], for_everyone: bool) -> str:
        selection = {
            "conversation_id": conversation_id,
            "message_ids": sorted(message_ids),
            "for_everyone": for_everyone,
        }
        encoded = json.dumps(selection, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(encoded).hexdigest()

    def replayed(self, actor: str, request_id: str, fingerprint: str, now_ms: int) -> bool:
        entry = self._entries(actor).get(request_id)
        if not self._live(entry, now_ms):
            return False
        if entry["fingerprint"] != fingerprint:
            raise ServiceError(
                ErrorCode.INVALID_INPUT_PAYLOAD,
                "This request was already used for a different deletion. Reload and try again.",
            )
        return True

    def prepare(self, actor: str, request_id: str, fingerprint: str,
                now_ms: int) -> MessageDeletionReceiptChange:
        entries = {
            key: entry for key, entry in self._entries(actor).items()
            if self._live(entry, now_ms)
        }
        if len(entries) >= MAX_RECEIPTS_PER_ACCOUNT:
            raise ServiceError(ErrorCode.RATE_LIMITED, "Too many recent deletions. Try again later.")
        entries[request_id] = {"fingerprint": fingerprint, "created_at_ms": now_ms}
        previous = self._state.account_features.get(actor)
        return MessageDeletionReceiptChange(previous, {**(previous or {}), FEATURE_KEY: entries})

    def apply(self, actor: str, change: MessageDeletionReceiptChange) -> None:
        self._state.account_features[actor] = change.updated

    def rollback(self, actor: str, change: MessageDeletionReceiptChange) -> None:
        if change.previous is None:
            self._state.account_features.pop(actor, None)
        else:
            self._state.account_features[actor] = change.previous

    def _entries(self, actor: str) -> dict:
        entries = self._state.account_features.get(actor, {}).get(FEATURE_KEY, {})
        if not isinstance(entries, dict):
            raise ServiceError(ErrorCode.UNKNOWN, "Message deletion receipts are unavailable.")
        return entries

    @staticmethod
    def _live(entry: object, now_ms: int) -> bool:
        return (
            isinstance(entry, dict) and isinstance(entry.get("fingerprint"), str)
            and len(entry["fingerprint"]) == 64 and type(entry.get("created_at_ms")) is int
            and now_ms - entry["created_at_ms"] < RECEIPT_TTL_MS
        )
