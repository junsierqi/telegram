"""Block-user list + per-conversation mute (M98).

Two related but independent surfaces:

  * Block list: A blocks B prevents B's MESSAGE_SEND from delivering when
    the conversation is a 1:1 between exactly the two of them. Group
    membership is not affected — Telegram itself doesn't quietly drop
    blocked users from groups, it leaves moderation to admins.

  * Per-conversation mute: a flag the client uses to suppress local
    notifications. Server stores it + exposes via conversation_sync; we
    don't filter pushes on the server because the muted user still wants
    badge counts and history.

Both preferences are included in state persistence.
"""
from __future__ import annotations

import time
from typing import Callable, Optional

from ..protocol import ErrorCode, ServiceError
from ..state import BlockedUserEntry, ConversationMuteEntry, InMemoryState
from .conversation_preferences import (
    advance_preference_version,
    restore_preference_version,
)


class BlockMuteService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
    ) -> None:
        self._state = state
        self._clock = clock or time.time
        self._lock = state.account_settings_lock

    # ---- block ----

    def block(self, blocker_user_id: str, target_user_id: str) -> None:
        if not target_user_id or target_user_id == blocker_user_id:
            raise ServiceError(ErrorCode.CONTACT_SELF_NOT_ALLOWED)
        if target_user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        now_ms = int(self._clock() * 1000)
        with self._lock, self._state.persistence_guard():
            previous = self._state.blocked_users.get(blocker_user_id)
            entries = previous or []
            if any(entry.target_user_id == target_user_id for entry in entries):
                raise ServiceError(ErrorCode.ALREADY_BLOCKED)
            self._state.blocked_users[blocker_user_id] = [*entries, BlockedUserEntry(
                target_user_id=target_user_id,
                blocked_at_ms=now_ms,
            )]
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.blocked_users.pop(blocker_user_id, None)
                else:
                    self._state.blocked_users[blocker_user_id] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save blocked users. Try again.") from None

    def unblock(self, blocker_user_id: str, target_user_id: str) -> None:
        with self._lock, self._state.persistence_guard():
            entries = self._state.blocked_users.get(blocker_user_id, [])
            new_entries = [entry for entry in entries if entry.target_user_id != target_user_id]
            if len(new_entries) == len(entries):
                raise ServiceError(ErrorCode.NOT_BLOCKED)
            self._state.blocked_users[blocker_user_id] = new_entries
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.blocked_users[blocker_user_id] = entries
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save blocked users. Try again.") from None

    def list_blocked(self, blocker_user_id: str) -> list[BlockedUserEntry]:
        with self._lock:
            return list(self._state.blocked_users.get(blocker_user_id, []))

    def is_blocked_by(self, blocker_user_id: str, candidate_target: str) -> bool:
        """Returns True if blocker_user_id has put candidate_target on their
        block list. Used by the chat send path to refuse messages from a
        sender the recipient blocked.
        """
        with self._lock:
            entries = self._state.blocked_users.get(blocker_user_id, [])
            return any(entry.target_user_id == candidate_target for entry in entries)

    # ---- mute ----

    def set_mute(
        self, user_id: str, conversation_id: str, muted_until_ms: int,
    ) -> int:
        """muted_until_ms semantics:
            0  -> not muted (delete the entry)
           -1  -> muted forever
            N  -> muted until ms-epoch N (clipped to >= now if in past)
        Returns the persisted muted_until_ms.
        """
        if type(muted_until_ms) is not int or not -9007199254740991 <= muted_until_ms <= 9007199254740991:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not conversation_id:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        conversation = self._state.conversations.get(conversation_id)
        if conversation is None:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        if user_id not in conversation.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        with (
            self._state.conversation_preferences_lock,
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            key = (user_id, conversation_id)
            previous = self._state.conversation_mutes.get(key)
            previous_version = self._state.conversation_preference_versions.get(key)
            if (previous.muted_until_ms if previous is not None else 0) == muted_until_ms:
                return muted_until_ms
            if muted_until_ms == 0:
                self._state.conversation_mutes.pop(key, None)
                stored = 0
            else:
                stored = muted_until_ms
                self._state.conversation_mutes[key] = ConversationMuteEntry(
                    user_id=user_id,
                    conversation_id=conversation_id,
                    muted_until_ms=stored,
                )
            try:
                advance_preference_version(self._state, user_id, conversation_id)
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.conversation_mutes.pop(key, None)
                else:
                    self._state.conversation_mutes[key] = previous
                restore_preference_version(self._state, user_id, conversation_id, previous_version)
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save notifications for this chat. Try again.") from None
        return stored

    def get_mute(self, user_id: str, conversation_id: str) -> int:
        with self._state.conversation_preferences_lock:
            key = (user_id, conversation_id)
            entry = self._state.conversation_mutes.get(key)
            if entry is None:
                return 0
            if 0 < entry.muted_until_ms <= int(self._clock() * 1000):
                self._state.conversation_mutes.pop(key, None)
                return 0
            return entry.muted_until_ms

    def describe(self) -> str:
        return (
            f"block + mute service — "
            f"{sum(len(v) for v in self._state.blocked_users.values())} blocks, "
            f"{len(self._state.conversation_mutes)} active mutes"
        )
