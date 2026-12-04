"""Durable text-send identity; an operation key never grants account access."""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import re

from .protocol import ErrorCode, ServiceError


_REQUEST_ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}", re.ASCII)


@dataclass(frozen=True, slots=True)
class MessageSendReceipt:
    user_id: str
    request_id: str
    conversation_id: str
    message_id: str
    fingerprint: str

    def __post_init__(self) -> None:
        if (not all(isinstance(value, str) and value for value in (
                self.user_id, self.request_id, self.conversation_id, self.message_id, self.fingerprint))
                or not _REQUEST_ID.fullmatch(self.request_id)
                or len(self.user_id) > 256 or len(self.conversation_id) > 128
                or len(self.message_id) > 256
                or re.fullmatch(r"[0-9a-f]{64}", self.fingerprint, re.ASCII) is None):
            raise ValueError("Invalid stored message send receipt.")


def validate_send_request_id(value: object) -> str:
    if not isinstance(value, str) or (value and not _REQUEST_ID.fullmatch(value)):
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid message operation identifier.")
    return value


def send_intent_fingerprint(
    conversation_id: str,
    text: str,
    reply_to_message_id: str,
    silent: bool,
    scheduled_at_ms: int,
    formatting: dict | None,
) -> str:
    # The original requested time remains part of the intent after it passes.
    # JSON escaping gives one portable encoding without locale-dependent bytes.
    intent = {
        "conversation_id": conversation_id,
        "text": text,
        "reply_to_message_id": reply_to_message_id,
        "silent": bool(silent),
        "scheduled_at_ms": scheduled_at_ms,
        "formatting": formatting or None,
    }
    encoded = json.dumps(intent, sort_keys=True, separators=(",", ":"), ensure_ascii=True)
    return hashlib.sha256(encoded.encode("ascii")).hexdigest()
