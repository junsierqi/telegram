"""Viewer-scoped pin ownership and ordered subsets of the original messages."""
from __future__ import annotations

import hashlib
import json
from bisect import bisect_left, bisect_right
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

from .protocol import ErrorCode, ServiceError

if TYPE_CHECKING:
    from .state import ConversationRecord


PRIVATE_PIN_USERS_KEY = "private_pin_user_ids"
PIN_OWNER_KEY = "pin_owner_user_id"


@dataclass(frozen=True, slots=True)
class PinnedMessagesPage:
    messages: list[dict[str, Any]]
    selected: dict[str, Any] | None
    count: int
    matched_count: int
    start_index: int
    selected_index: int
    top_message_id: str
    oldest_message_id: str
    next_before_message_id: str
    next_after_message_id: str
    state_token: str
    page_token: str
    target: dict[str, Any] | None
    target_is_old: bool


def _token(value: list[Any]) -> str:
    encoded = json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def pinned_messages_page(
    conversation: ConversationRecord, viewer: str, visible: list[dict[str, Any]],
    *, around_message_id: str = "", include_anchor: bool = True,
    before_message_id: str = "", after_message_id: str = "", limit: int = 50,
    text_query: str = "", expected_token: str = "", sender_user_id: str = "",
    around_created_at_ms: int = 0,
) -> PinnedMessagesPage:
    # Message identifiers are opaque, including random Saved Messages identifiers.
    positions = {message["message_id"]: index for index, message in enumerate(visible)}
    pins = [message for message in visible if pinned_for_viewer(conversation, message, viewer)]
    identifiers = [message["message_id"] for message in pins]
    state_token = _token([conversation.conversation_id, viewer, identifiers])
    needle = text_query.strip().casefold()
    matches = [message for message in pins
               if needle in str(message.get("text", "")).casefold()
               and (not sender_user_id or message.get("sender_user_id") == sender_user_id)]
    matched_ids = [message["message_id"] for message in matches]
    page_token = _token([state_token, text_query, sender_user_id, matched_ids])
    if expected_token and expected_token != page_token:
        raise ServiceError(ErrorCode.MESSAGE_PINS_CONFLICT)
    target = None
    selected_index = len(pins) - 1
    if around_created_at_ms and pins:
        eligible = [index for index, message in enumerate(pins)
                    if int(message.get("created_at_ms", 0)) <= around_created_at_ms]
        selected_index = eligible[-1] if eligible else 0
    if around_message_id:
        position = positions.get(around_message_id)
        if position is None:
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
        target = visible[position]
        pin_positions = [positions[identifier] for identifier in identifiers]
        insertion = (bisect_right if include_anchor else bisect_left)(pin_positions, position)
        selected_index = max(0, insertion - 1) if pins else -1
    selected = pins[selected_index] if pins else None
    if before_message_id or after_message_id:
        anchor = before_message_id or after_message_id
        if anchor not in matched_ids:
            raise ServiceError(ErrorCode.MESSAGE_PINS_CONFLICT)
        index = matched_ids.index(anchor)
        start = max(0, index - limit) if before_message_id else index + 1
        end = index if before_message_id else min(len(matches), start + limit)
    else:
        selected_position = positions[selected["message_id"]] if selected else -1
        match_positions = [positions[identifier] for identifier in matched_ids]
        index = max(0, bisect_right(match_positions, selected_position) - 1)
        start = max(0, min(index - limit // 2, len(matches) - limit))
        end = min(len(matches), start + limit)
    page = matches[start:end]
    return PinnedMessagesPage(
        page, selected, len(pins), len(matches), start, selected_index,
        identifiers[-1] if pins else "", identifiers[0] if pins else "",
        page[0]["message_id"] if page and start > 0 else "",
        page[-1]["message_id"] if page and end < len(matches) else "",
        state_token, page_token, target,
        bool(target and pins and positions[target["message_id"]] < positions[identifiers[-1]]),
    )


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
