"""Typed call actions and the chat/history transaction boundary."""
from __future__ import annotations

from contextlib import AbstractContextManager
import re
from typing import Protocol

from ..protocol import CallMessagePayload, MessageDeliverPayload
from ..state import CallHistoryRecord, ConversationRecord, InMemoryState


CallMessageIndex = dict[str, dict[str, dict]]


MAX_CALL_DURATION_MS = (1 << 53) - 1
_IDENTIFIER = re.compile(r"[A-Za-z0-9_-]{1,128}")
_TERMINAL_OUTCOMES = frozenset({"ended", "declined", "canceled", "missed"})


def call_message_payload(value: object) -> CallMessagePayload | None:
    if not isinstance(value, dict):
        return None
    identifier = value.get("call_id")
    kind = value.get("kind")
    outcome = value.get("outcome")
    duration = value.get("duration_ms")
    if (not isinstance(identifier, str) or _IDENTIFIER.fullmatch(identifier) is None
            or kind not in ("audio", "video") or not isinstance(outcome, str)
            or outcome not in _TERMINAL_OUTCOMES or type(duration) is not int
            or not 0 <= duration <= MAX_CALL_DURATION_MS
            or (outcome != "ended" and duration != 0)):
        return None
    return CallMessagePayload(identifier, kind, outcome, duration)


def linked_call_message(
    state: InMemoryState, record: CallHistoryRecord, message_index: CallMessageIndex | None = None,
) -> tuple[ConversationRecord, dict] | None:
    if not record.conversation_id or not record.message_id:
        return None
    conversation = state.conversations.get(record.conversation_id)
    if (conversation is None or conversation.effective_peer_kind != "user"
            or set(conversation.participant_user_ids) != {
                record.caller_user_id, record.callee_user_id,
            }):
        return None
    if message_index is None:
        message = next((item for item in conversation.messages
                        if item.get("message_id") == record.message_id), None)
    else:
        messages = message_index.get(conversation.conversation_id)
        if messages is None:
            messages = {}
            for item in conversation.messages:
                identifier = item.get("message_id")
                if isinstance(identifier, str):
                    messages.setdefault(identifier, item)
            message_index[conversation.conversation_id] = messages
        message = messages.get(record.message_id)
    if message is None or message.get("sender_user_id") != record.caller_user_id:
        return None
    action = call_message_payload(message.get("call_action"))
    if (action is None or action.call_id != record.call_id
            or action.kind != record.kind or action.outcome != record.outcome):
        return None
    return conversation, message


def call_history_message_visible(
    state: InMemoryState, record: CallHistoryRecord, actor: str,
    message_index: CallMessageIndex | None = None,
) -> bool:
    if not record.conversation_id and not record.message_id:
        return True  # Legacy durable results have no fabricated chat message.
    linked = linked_call_message(state, record, message_index)
    if linked is None:
        return False
    conversation, message = linked
    view = state.history_views.get((actor, conversation.conversation_id))
    return (not message.get("deleted")
            and (view is None or message["message_id"] not in view.hidden_message_ids))


def call_message_participant(
    state: InMemoryState, conversation: ConversationRecord, message: dict, actor: str,
) -> bool:
    action = call_message_payload(message.get("call_action"))
    record = state.call_history.get(action.call_id) if action is not None else None
    if record is None or actor not in (record.caller_user_id, record.callee_user_id):
        return False
    linked = linked_call_message(state, record)
    return linked is not None and linked[0] is conversation and linked[1] is message


class CallHistoryMessages(Protocol):
    """The signaling service never acquires its lock from inside chat mutations."""

    def call_history_mutation(self) -> AbstractContextManager[None]: ...

    def record_call_result(
        self, record: CallHistoryRecord,
    ) -> tuple[CallHistoryRecord, MessageDeliverPayload]: ...

    def delete_call_messages(
        self, records: list[CallHistoryRecord], actor: str, for_everyone: bool,
    ) -> AbstractContextManager[None]: ...
