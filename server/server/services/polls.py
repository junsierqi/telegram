"""Polls service (M102).

Polls are stored as a special variant of message inside a conversation's
`messages` list — same routing, paging, and history retention as any
other message. The poll-specific state lives in the message dict under
the `poll` key:

    {
      "message_id": "msg_poll_<n>",
      "sender_user_id": "u_alice",
      "text": "<question>",
      "created_at_ms": ...,
      "poll": {
          "options": ["yes", "no"],
          "multiple_choice": False,
          "closed": False,
          "votes": {"u_bob": [0]},   # user_id -> list of option indices
      }
    }

Tallies are computed from `votes` on each request; we don't double-store
them. Voters can change their vote by sending a fresh POLL_VOTE; the
service overwrites their entry. Multi-choice polls accept any number of
distinct indices per request; single-choice polls require exactly one.
"""
from __future__ import annotations

import threading
import time
import uuid
from copy import deepcopy
from typing import Callable

from ..protocol import ErrorCode, ServiceError
from ..state import ConversationRecord, InMemoryState


class PollsService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
        commit_message: Callable[[ConversationRecord, dict, int], None] | None = None,
        commit_update: Callable[[ConversationRecord, dict], None] | None = None,
    ) -> None:
        self._state = state
        self._clock = clock or time.time
        self._commit_message = commit_message
        self._commit_update = commit_update or (lambda _conversation, _message: self._state.save_runtime_state())
        self._lock = threading.Lock()

    # ---- create ------------------------------------------------------

    def create(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        question: str,
        options: list[str],
        multiple_choice: bool,
    ) -> dict:
        if conversation_id not in self._state.conversations:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        conv = self._state.conversations[conversation_id]
        if sender_user_id not in conv.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        if not isinstance(question, str) or type(multiple_choice) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not isinstance(options, list) or len(options) > 12 or any(not isinstance(option, str) for option in options):
            raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
        question = question.strip()
        if not question:
            raise ServiceError(ErrorCode.EMPTY_MESSAGE)
        if len(question.encode("utf-16-le", errors="surrogatepass")) > 510:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        cleaned_options = [option.strip() for option in options]
        if len(options) < 2:
            raise ServiceError(ErrorCode.POLL_TOO_FEW_OPTIONS)
        if any(not option or len(option.encode("utf-16-le", errors="surrogatepass")) > 200 for option in cleaned_options):
            raise ServiceError(ErrorCode.POLL_INVALID_OPTION)

        message_id = f"msg_poll_{uuid.uuid4().hex[:12]}"
        now_ms = int(self._clock() * 1000)
        record = {
            "message_id": message_id,
            "sender_user_id": sender_user_id,
            "text": question,
            "created_at_ms": now_ms,
            "poll": {
                "options": cleaned_options,
                "multiple_choice": multiple_choice,
                "closed": False,
                "votes": {},
                "revision": 1,
            },
        }
        if self._commit_message is not None:
            self._commit_message(conv, record, now_ms)
        else:
            with self._lock:
                conv.messages.append(record)
                self._state.save_runtime_state()
        return record

    # ---- vote --------------------------------------------------------

    def vote(
        self,
        *,
        conversation_id: str,
        message_id: str,
        voter_user_id: str,
        option_indices: list[int],
    ) -> dict:
        if (not isinstance(option_indices, list) or not 1 <= len(option_indices) <= 12
                or any(type(index) is not int for index in option_indices)):
            raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
        unique = sorted(set(option_indices))
        with self._lock:
            msg, conversation = self._lookup_poll(conversation_id, message_id, voter_user_id)
            poll = msg["poll"]
            if poll["closed"]:
                raise ServiceError(ErrorCode.POLL_CLOSED)
            opt_count = len(poll["options"])
            if any(i < 0 or i >= opt_count for i in unique) or (not poll["multiple_choice"] and len(unique) != 1):
                raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
            previous = poll["votes"].get(voter_user_id)
            if previous == unique:
                return deepcopy(msg)
            revision = poll.get("revision", 0)
            poll["votes"][voter_user_id] = unique
            poll["revision"] = revision + 1
            try:
                self._commit_update(conversation, msg)
            except Exception as error:
                if previous is None:
                    poll["votes"].pop(voter_user_id, None)
                else:
                    poll["votes"][voter_user_id] = previous
                poll["revision"] = revision
                if isinstance(error, ServiceError):
                    raise
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save this vote. Try again.") from None
            return deepcopy(msg)

    # ---- close -------------------------------------------------------

    def close(
        self,
        *,
        conversation_id: str,
        message_id: str,
        actor_user_id: str,
    ) -> dict:
        with self._lock:
            msg, conversation = self._lookup_poll(conversation_id, message_id, actor_user_id)
            if msg["sender_user_id"] != actor_user_id:
                raise ServiceError(ErrorCode.POLL_CLOSE_DENIED)
            if msg["poll"]["closed"]:
                return deepcopy(msg)
            revision = msg["poll"].get("revision", 0)
            msg["poll"]["closed"] = True
            msg["poll"]["revision"] = revision + 1
            try:
                self._commit_update(conversation, msg)
            except Exception as error:
                msg["poll"]["closed"] = False
                msg["poll"]["revision"] = revision
                if isinstance(error, ServiceError):
                    raise
                raise ServiceError(ErrorCode.UNKNOWN, "Could not close this poll. Try again.") from None
            return deepcopy(msg)

    def get(self, conversation_id: str, message_id: str, viewer: str) -> dict:
        with self._lock:
            message, _conversation = self._lookup_poll(conversation_id, message_id, viewer)
            return deepcopy(message)

    # ---- helpers -----------------------------------------------------

    def _lookup_poll(
        self, conversation_id: str, message_id: str, actor_user_id: str,
    ) -> tuple[dict, "object"]:
        if conversation_id not in self._state.conversations:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        conv = self._state.conversations[conversation_id]
        if actor_user_id not in conv.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        view = self._state.history_views.get((actor_user_id, conversation_id))
        if view is not None and message_id in view.hidden_message_ids:
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
        for m in conv.messages:
            if m.get("message_id") == message_id and not (m.get("deleted") or m.get("scheduled")):
                if not isinstance(m.get("poll"), dict):
                    raise ServiceError(ErrorCode.NOT_A_POLL)
                return m, conv
        raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)

    @staticmethod
    def descriptor_from_message(message: dict, viewer: str = "") -> dict | None:
        """Build the wire-shape PollDescriptor (as a dict) for clients.
        Returns None for non-poll messages so MessageDescriptor can leave
        the field as None."""
        poll = message.get("poll")
        if not isinstance(poll, dict) or message.get("deleted") or message.get("scheduled"):
            return None
        votes = poll.get("votes", {}).copy()
        tallies = [0] * len(poll.get("options", []))
        for picks in votes.values():
            for idx in picks:
                if 0 <= idx < len(tallies):
                    tallies[idx] += 1
        return {
            "options": [
                {"text": text, "vote_count": tallies[i]}
                for i, text in enumerate(poll.get("options", []))
            ],
            "multiple_choice": bool(poll.get("multiple_choice", False)),
            "closed": bool(poll.get("closed", False)),
            "total_voters": len(votes),
            "revision": int(poll.get("revision", 0)),
            "my_choices": list(votes.get(viewer, ())) if viewer else None,
        }

    def describe(self) -> str:
        n = sum(
            1
            for c in self._state.conversations.values()
            for m in c.messages
            if isinstance(m.get("poll"), dict)
        )
        return f"polls service tracks {n} polls across conversations"
