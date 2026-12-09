"""Private pin ownership, kept atomically with its original message."""
from __future__ import annotations

from typing import TYPE_CHECKING, Any

from .protocol import ErrorCode, ServiceError

if TYPE_CHECKING:
    from .state import ConversationRecord


PRIVATE_PIN_USERS_KEY = "private_pin_user_ids"
PIN_OWNER_KEY = "pin_owner_user_id"


def is_private_pin_peer(conversation: ConversationRecord) -> bool:
    return (
        conversation.effective_peer_kind == "user"
        and 0 < len(conversation.participant_user_ids) <= 2
    )


def _private_users(conversation: ConversationRecord, message: dict[str, Any]) -> set[str]:
    participants = set(conversation.participant_user_ids)
    if PRIVATE_PIN_USERS_KEY not in message:
        return participants if message.get("pinned", False) else set()
    value = message[PRIVATE_PIN_USERS_KEY]
    if (
        not isinstance(value, list) or not value
        or any(not isinstance(owner, str) for owner in value)
        or len(value) != len(set(value)) or not set(value) < participants
        or message.get("pinned", False)
    ):
        raise ServiceError(ErrorCode.UNKNOWN, "Private pin state is unavailable.")
    return set(value)


def pinned_for_viewer(conversation: ConversationRecord, message: dict[str, Any], viewer: str) -> bool:
    if message.get("deleted"):
        return False
    if not is_private_pin_peer(conversation) or not viewer:
        return bool(message.get("pinned", False))
    return viewer in _private_users(conversation, message)


def pin_update(
    conversation: ConversationRecord, message: dict[str, Any], actor: str, pinned: bool, only_for_me: bool,
) -> tuple[bool, list[str] | None] | None:
    if type(pinned) is not bool or type(only_for_me) is not bool:
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
    if actor not in conversation.participant_user_ids:
        raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
    if only_for_me and not is_private_pin_peer(conversation):
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Only private messages support this pin scope.")
    if not is_private_pin_peer(conversation):
        return None if bool(message.get("pinned", False)) == pinned else (pinned, None)
    previous = _private_users(conversation, message)
    participants = set(conversation.participant_user_ids)
    if only_for_me:
        desired = set(previous)
        if pinned:
            desired.add(actor)
        else:
            desired.discard(actor)
    else:
        desired = set(participants) if pinned else set()
    if desired == previous:
        return None
    return desired == participants, sorted(desired) if desired and desired != participants else None


def apply_pin_update(message: dict[str, Any], update: tuple[bool, list[str] | None]) -> None:
    pinned, owners = update
    message["pinned"] = pinned
    if owners is None:
        message.pop(PRIVATE_PIN_USERS_KEY, None)
    else:
        message[PRIVATE_PIN_USERS_KEY] = owners


def private_pin_change_visible(change: dict[str, Any], viewer: str) -> bool:
    owner = change.get(PIN_OWNER_KEY, "")
    return not owner or owner == viewer


def erase_private_pin_owner(
    conversation: ConversationRecord, message: dict[str, Any], erased_user: str,
) -> dict[str, Any]:
    value = message.get(PRIVATE_PIN_USERS_KEY)
    if not isinstance(value, list):
        return message
    participants = set(conversation.participant_user_ids)
    retained = {
        owner for owner in value
        if isinstance(owner, str) and owner != erased_user and owner in participants
    }
    result = dict(message)
    apply_pin_update(result, (
        bool(participants) and retained == participants,
        sorted(retained) if retained and retained != participants else None,
    ))
    return result if result != message else message
