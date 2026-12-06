"""Owner-private conversation flag state and its independent durable watermark."""

from __future__ import annotations

from ..protocol import ConversationPreferencesStatePayload, ErrorCode, ServiceError
from ..state import InMemoryState

MAX_PREFERENCE_VERSION = 2147483647


def preference_version(state: InMemoryState, user_id: str, conversation_id: str) -> int:
    with state.conversation_preferences_lock:
        return state.conversation_preference_versions.get((user_id, conversation_id), 0)


def advance_preference_version(state: InMemoryState, user_id: str, conversation_id: str) -> None:
    # The caller owns the preference domain and persistence guard, and restores
    # this entry with the flags before releasing them if the transaction fails.
    key = (user_id, conversation_id)
    version = state.conversation_preference_versions.get(key, 0)
    if version >= MAX_PREFERENCE_VERSION:
        raise ServiceError(ErrorCode.UNKNOWN, "Conversation preferences could not be updated.")
    state.conversation_preference_versions[key] = version + 1


def restore_preference_version(
        state: InMemoryState, user_id: str, conversation_id: str, previous: int | None) -> None:
    key = (user_id, conversation_id)
    if previous is None:
        state.conversation_preference_versions.pop(key, None)
    else:
        state.conversation_preference_versions[key] = previous


def preference_snapshot(
        state: InMemoryState, user_id: str, conversation_id: str) -> ConversationPreferencesStatePayload | None:
    with state.conversation_preferences_lock:
        conversation = state.conversations.get(conversation_id)
        if conversation is None or user_id not in conversation.participant_user_ids:
            return None
        mute = state.conversation_mutes.get((user_id, conversation_id))
        return ConversationPreferencesStatePayload(
            conversation_id=conversation_id,
            user_id=user_id,
            pinned=conversation_id in state.pinned_conversations.get(user_id, ()),
            archived=conversation_id in state.archived_conversations.get(user_id, ()),
            unread_mark=conversation_id in state.conversation_unread_marks.get(user_id, ()),
            muted_until_ms=mute.muted_until_ms if mute is not None else 0,
            version=state.conversation_preference_versions.get((user_id, conversation_id), 0),
        )
