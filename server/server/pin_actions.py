"""Typed server-generated pin service actions in ordinary chat history."""
from __future__ import annotations

from typing import Any

from .protocol import ErrorCode, PinMessageActionPayload, ServiceError


def pin_action_payload(value: object) -> PinMessageActionPayload | None:
    if value is None:
        return None
    if (
        not isinstance(value, dict) or set(value) != {"message_id", "notify_members"}
        or not isinstance(value.get("message_id"), str) or not value["message_id"]
        or type(value.get("notify_members")) is not bool
    ):
        raise ServiceError(ErrorCode.UNKNOWN, "Pin service action is unavailable.")
    return PinMessageActionPayload(value["message_id"], value["notify_members"])


def reject_pin_action_mutation(message: dict[str, Any]) -> None:
    if pin_action_payload(message.get("pin_action")) is not None:
        raise ServiceError(
            ErrorCode.CONVERSATION_PERMISSION_DENIED,
            "Pin service messages do not support this action.",
        )
