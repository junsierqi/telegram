"""Bounded message snapshots; supplied vCard text never establishes identity."""

from __future__ import annotations

import hashlib
import json
from dataclasses import dataclass

from .message_sends import validate_send_request_id
from .protocol import ErrorCode, MessageSendContactOnceRequestPayload, ServiceError

MAX_VCARD_BYTES = 32 * 1024


def _invalid() -> ServiceError:
    return ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid contact card content.")


def _text(value: object, maximum: int, *, required: bool = False) -> str:
    if not isinstance(value, str) or len(value) > maximum or (required and not value.strip()):
        raise _invalid()
    try:
        value.encode("utf-8")
    except UnicodeEncodeError:
        raise _invalid() from None
    if any(ord(character) < 32 or ord(character) == 127 for character in value):
        raise _invalid()
    return value


def _vcard(value: object) -> str:
    if not isinstance(value, str) or len(value) > MAX_VCARD_BYTES:
        raise _invalid()
    try:
        encoded = value.encode("utf-8")
    except UnicodeEncodeError:
        raise _invalid() from None
    if len(encoded) > MAX_VCARD_BYTES or any(
        (ord(character) < 32 and character not in "\r\n\t") or ord(character) == 127
        for character in value
    ):
        raise _invalid()
    if not value:
        return ""
    lines: list[str] = []
    for line in value.removeprefix("\ufeff").split("\n"):
        line = line.removesuffix("\r")
        if line.startswith((" ", "\t")) and lines:
            lines[-1] += line[1:]
        elif line.strip():
            lines.append(line)
    if (
        len(lines) < 3
        or lines[0].strip().upper() != "BEGIN:VCARD"
        or lines[-1].strip().upper() != "END:VCARD"
    ):
        raise _invalid()
    versions = []
    for line in lines[1:-1]:
        name, separator, content = line.partition(":")
        property_name = name.split(";", 1)[0].rsplit(".", 1)[-1].upper()
        if property_name in ("BEGIN", "END"):
            raise _invalid()
        if separator and property_name == "VERSION":
            versions.append(content)
    if len(versions) != 1 or versions[0] not in ("2.1", "3.0", "4.0"):
        raise _invalid()
    return value


@dataclass(frozen=True, slots=True)
class ContactCardIntent:
    conversation_id: str
    request_id: str
    target_user_id: str
    display_name: str
    vcard: str

    @classmethod
    def from_payload(cls, payload: MessageSendContactOnceRequestPayload) -> ContactCardIntent:
        conversation_id = _text(payload.conversation_id, 128, required=True)
        request_id = validate_send_request_id(payload.request_id)
        if not request_id:
            raise _invalid()
        target_user_id = _text(payload.target_user_id, 128)
        display_name = _text(payload.display_name, 256, required=not target_user_id)
        vcard = _vcard(payload.vcard)
        if not target_user_id and not vcard:
            raise _invalid()
        return cls(conversation_id, request_id, target_user_id, display_name, vcard)

    def fingerprint(self) -> str:
        # Registered display names are resolved once from public account data.
        # A retry remains the same intent after a rename or contact removal.
        content = {
            "operation": "message_send_contact_once",
            "conversation_id": self.conversation_id,
            "target_user_id": self.target_user_id,
            "display_name": self.display_name if not self.target_user_id else "",
            "vcard": self.vcard,
        }
        encoded = json.dumps(content, sort_keys=True, separators=(",", ":"), ensure_ascii=True)
        return hashlib.sha256(encoded.encode("ascii")).hexdigest()
