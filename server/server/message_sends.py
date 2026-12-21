"""Durable message-send identity; an operation key never grants account access."""

from __future__ import annotations

import hashlib
import json
import re
import secrets
from dataclasses import dataclass

from .protocol import ErrorCode, ServiceError

_REQUEST_ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}", re.ASCII)
SCHEDULE_REPEAT_PERIODS = frozenset(
    (0, 86400, 604800, 1209600, 2592000, 7862400, 15724800, 31536000)
)


MEDIA_GROUP_MAX_ITEMS = 10
_MEDIA_GROUP_ID = re.compile(r"media_group_[0-9a-f]{32}", re.ASCII)


def new_media_group_id() -> str:
    return "media_group_" + secrets.token_hex(16)


def optional_media_group_id(value: object) -> str:
    if not isinstance(value, str) or (value and not _MEDIA_GROUP_ID.fullmatch(value)):
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid photo group identity.")
    return value


def photo_group_sizes(messages: list[dict]) -> dict[str, int]:
    """Validate stored photo membership, including surviving single members."""
    result: dict[str, int] = {}
    previous = ""
    for message in messages:
        if not isinstance(message, dict):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid photo group member.")
        identifier = optional_media_group_id(message.get("grouped_id", ""))
        if identifier:
            if (not message.get("photo") or (identifier != previous and identifier in result)
                    or result.get(identifier, 0) >= MEDIA_GROUP_MAX_ITEMS):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid photo group members.")
            result[identifier] = result.get(identifier, 0) + 1
        previous = identifier
    return result


def validate_schedule_repeat_period(value: object) -> int:
    if type(value) is not int or value not in SCHEDULE_REPEAT_PERIODS:
        raise ServiceError(
            ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a supported schedule repeat period."
        )
    return value


@dataclass(frozen=True, slots=True)
class MessageSendReceipt:
    user_id: str
    request_id: str
    conversation_id: str
    message_id: str
    fingerprint: str
    message_ids: tuple[str, ...] = ()

    def __post_init__(self) -> None:
        if (not all(isinstance(value, str) and value for value in (
                self.user_id, self.request_id, self.conversation_id, self.message_id, self.fingerprint))
                or not _REQUEST_ID.fullmatch(self.request_id)
                or len(self.user_id) > 256 or len(self.conversation_id) > 128
                or len(self.message_id) > 256
                or re.fullmatch(r"[0-9a-f]{64}", self.fingerprint, re.ASCII) is None):
            raise ValueError("Invalid stored message send receipt.")
        if (not isinstance(self.message_ids, (list, tuple)) or len(self.message_ids) > MEDIA_GROUP_MAX_ITEMS
                or any(not isinstance(value, str) or not value or len(value) > 256
                       for value in self.message_ids)
                or len(set(self.message_ids)) != len(self.message_ids)
                or (self.message_ids and (len(self.message_ids) < 2
                                         or self.message_ids[0] != self.message_id))):
            raise ValueError("Invalid stored message batch receipt.")
        object.__setattr__(self, "message_ids", tuple(self.message_ids))


def validate_send_request_id(value: object) -> str:
    if not isinstance(value, str) or (value and not _REQUEST_ID.fullmatch(value)):
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid message operation identifier.")
    return value


def validate_clear_draft(value: object) -> bool:
    if type(value) is not bool:
        raise ServiceError(
            ErrorCode.INVALID_INPUT_PAYLOAD, "The draft clearing policy must be a Boolean."
        )
    return value


def intent_fingerprint(content: dict) -> str:
    """Keep the durable canonical encoding shared by all message send intents."""
    encoded = json.dumps(content, sort_keys=True, separators=(",", ":"), ensure_ascii=True)
    return hashlib.sha256(encoded.encode("ascii")).hexdigest()


def send_intent_fingerprint(
    conversation_id: str,
    text: str,
    reply_to_message_id: str,
    silent: bool,
    scheduled_at_ms: int,
    formatting: dict | None,
    schedule_repeat_period: int = 0,
    clear_draft: bool = True,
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
    # Keep existing persisted one-off fingerprints byte-for-byte compatible.
    if schedule_repeat_period:
        intent["schedule_repeat_period"] = schedule_repeat_period
    if not validate_clear_draft(clear_draft):
        intent["clear_draft"] = False
    return intent_fingerprint(intent)


def forward_intent_fingerprint(
    source_conversation_id: str,
    source_message_id: str,
    target_conversation_id: str,
    drop_author: bool,
    drop_media_captions: bool,
    silent: bool = False,
    scheduled_at_ms: int = 0,
) -> str:
    intent = {
        "operation": "message_forward",
        "source_conversation_id": source_conversation_id,
        "source_message_id": source_message_id,
        "target_conversation_id": target_conversation_id,
        "drop_author": drop_author,
        "drop_media_captions": drop_media_captions,
    }
    if silent:
        intent["silent"] = True
    if scheduled_at_ms:
        intent["scheduled_at_ms"] = scheduled_at_ms
    return intent_fingerprint(intent)


def media_intent_fingerprint(
    conversation_id: str, filename: str, mime_type: str, contents: bytes,
    caption: str, options: dict, formatting: dict | None,
) -> str:
    return intent_fingerprint({
        "operation": "attachment_send_once",
        "conversation_id": conversation_id,
        "filename": filename,
        "mime_type": mime_type,
        "size_bytes": len(contents),
        "content_sha256": hashlib.sha256(contents).hexdigest(),
        "caption": caption,
        "silent": options.get("silent", False),
        "scheduled_at_ms": options.get("scheduled_at_ms", 0),
        "schedule_repeat_period": options.get("schedule_repeat_period", 0),
        "reply_to_message_id": options.get("reply_to_message_id", ""),
        "formatting": formatting or None,
        "document_media": options.get("document_media"),
        "clear_draft": options.get("clear_draft"),
    })
