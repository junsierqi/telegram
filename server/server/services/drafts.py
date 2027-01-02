"""Server-side per-(user, conversation) drafts (M99).

A draft is an unsent message text the user is half-typing. Storing it on
the server means it follows the user across devices — start typing on the
desktop, finish on the phone. Telegram does this. Implementation is a
simple keyed map; no message persistence in conversation history until
the actual MESSAGE_SEND fires.

Blank text without a Reply target auto-clears the draft. API send handlers
apply the original operation's policy through clear_if_current after success.
Text clears by default; media preserves unless its init explicitly requests
clearing. A newer draft must survive an older send finishing later.
"""
from __future__ import annotations

import threading
import time
from typing import Callable

from ..protocol import ErrorCode, ServiceError
from ..state import DraftRecord, InMemoryState
from .rich_text import message_formatting


class DraftsService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
    ) -> None:
        self._state = state
        self._clock = clock or time.time
        self._lock = threading.Lock()

    def save(
        self,
        user_id: str,
        conversation_id: str,
        text: str,
        *,
        reply_to_message_id: str = "",
        formatting: dict | None = None,
    ) -> tuple[DraftRecord, bool]:
        """Returns (record, cleared). Blank text without a Reply target
        auto-clears the draft and returns `cleared=True`. The returned
        record reflects the post-state — for cleared drafts it carries the
        empty text but the conversation_id field stays so the client can
        diff against its local cache."""
        if not isinstance(conversation_id, str) or not conversation_id:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        if conversation_id not in self._state.conversations:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        # Author must be a participant — drafts for conversations you can't
        # read are pointless and would leak conversation existence.
        conv = self._state.conversations[conversation_id]
        if user_id not in conv.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        if not isinstance(text, str) or not isinstance(reply_to_message_id, str):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Invalid chat draft.")
        formatting = message_formatting(text, formatting)

        now_ms = int(self._clock() * 1000)
        key = (user_id, conversation_id)
        cleared = not text.strip() and not reply_to_message_id
        record = DraftRecord(user_id, conversation_id, "" if cleared else text,
                             "" if cleared else reply_to_message_id, now_ms, None if cleared else formatting)
        with self._lock, self._state.persistence_guard():
            self._replace(key, None if cleared else record)
        return record, cleared

    def _replace(self, key: tuple[str, str], replacement: DraftRecord | None) -> bool:
        previous = self._state.drafts.get(key)
        if replacement is None:
            if previous is None:
                return False
            self._state.drafts.pop(key)
        else:
            self._state.drafts[key] = replacement
        try:
            self._state.save_runtime_state()
        except Exception:
            if previous is None:
                self._state.drafts.pop(key, None)
            else:
                self._state.drafts[key] = previous
            raise ServiceError(ErrorCode.UNKNOWN, "Could not save the chat draft. Try again.") from None
        return True

    def get(self, user_id: str, conversation_id: str) -> DraftRecord | None:
        if not isinstance(conversation_id, str):
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        with self._lock:
            return self._state.drafts.get((user_id, conversation_id))

    def clear_if_current(self, previous: DraftRecord | None) -> bool:
        if previous is None:
            return False
        key = (previous.user_id, previous.conversation_id)
        with self._lock, self._state.persistence_guard():
            return self._state.drafts.get(key) is previous and self._replace(key, None)

    def clear(self, user_id: str, conversation_id: str) -> bool:
        if not isinstance(conversation_id, str):
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        with self._lock, self._state.persistence_guard():
            return self._replace((user_id, conversation_id), None)

    def list_for_user(self, user_id: str) -> list[DraftRecord]:
        with self._lock:
            return [record for (uid, cid), record in self._state.drafts.items()
                    if uid == user_id and (conversation := self._state.conversations.get(cid))
                    and uid in conversation.participant_user_ids]

    def describe(self) -> str:
        return f"drafts service tracks {len(self._state.drafts)} drafts"
