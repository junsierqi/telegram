"""Per-user pinned + archived conversation flags (M100).

These flags are *per-user preferences*, not properties of the
conversation. Pinning conv_alice_bob from bob's account doesn't change
how alice sees that same conversation. Pinned ordering on the client is
the client's job — the server just persists which ids the user has
pinned/archived.

Both flags are independent: a chat can be pinned, archived, both, or
neither. Telegram's UI hides archived chats by default but
still lists them in a separate "Archived" folder; mirroring that is the
client's choice.
"""
from __future__ import annotations

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


class ConversationFlagsService:
    def __init__(self, state: InMemoryState) -> None:
        self._state = state
        self._lock = state.conversation_preferences_lock

    # ---- pinned ------------------------------------------------------

    def set_pinned(self, user_id: str, conversation_id: str, pinned: bool) -> bool:
        """Returns the post-state pinned bool. Raises UNKNOWN_CONVERSATION
        for ids that don't exist; raises CONVERSATION_ACCESS_DENIED if
        the user isn't a participant — pinning a conversation you can't
        read is meaningless and would leak existence."""
        self._guard(user_id, conversation_id)
        with self._lock, self._state.persistence_guard():
            previous = self._state.pinned_conversations.get(user_id)
            bag = set(previous or ())
            if pinned:
                bag.add(conversation_id)
            else:
                bag.discard(conversation_id)
            if bag == (previous or set()):
                return pinned
            if bag:
                self._state.pinned_conversations[user_id] = bag
            else:
                self._state.pinned_conversations.pop(user_id, None)
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001 - restore staged data for every storage failure
                if previous is None:
                    self._state.pinned_conversations.pop(user_id, None)
                else:
                    self._state.pinned_conversations[user_id] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save pinned chats. Try again.") from None
        return pinned

    def is_pinned(self, user_id: str, conversation_id: str) -> bool:
        with self._lock:
            return conversation_id in self._state.pinned_conversations.get(user_id, set())

    def list_pinned(self, user_id: str) -> set[str]:
        with self._lock:
            return set(self._state.pinned_conversations.get(user_id, set()))

    # ---- archived ----------------------------------------------------

    def set_archived(self, user_id: str, conversation_id: str, archived: bool) -> bool:
        self._guard(user_id, conversation_id)
        with self._lock, self._state.persistence_guard():
            previous = self._state.archived_conversations.get(user_id)
            bag = set(previous or ())
            if archived:
                bag.add(conversation_id)
            else:
                bag.discard(conversation_id)
            if bag == (previous or set()):
                return archived
            if bag:
                self._state.archived_conversations[user_id] = bag
            else:
                self._state.archived_conversations.pop(user_id, None)
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.archived_conversations.pop(user_id, None)
                else:
                    self._state.archived_conversations[user_id] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your archive. Try again.") from None
        return archived

    def is_archived(self, user_id: str, conversation_id: str) -> bool:
        with self._lock:
            return conversation_id in self._state.archived_conversations.get(user_id, set())

    def list_archived(self, user_id: str) -> set[str]:
        with self._lock:
            return set(self._state.archived_conversations.get(user_id, set()))

    # ---- helpers -----------------------------------------------------

    def _guard(self, user_id: str, conversation_id: str) -> None:
        if not conversation_id or conversation_id not in self._state.conversations:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        conv = self._state.conversations[conversation_id]
        if user_id not in conv.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)

    def describe(self) -> str:
        pinned = sum(len(s) for s in self._state.pinned_conversations.values())
        archived = sum(len(s) for s in self._state.archived_conversations.values())
        return f"conversation flags service ({pinned} pinned, {archived} archived)"
