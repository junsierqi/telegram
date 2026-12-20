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

import hashlib
import heapq
import threading
import time
import uuid
from contextlib import AbstractContextManager
from copy import deepcopy
from typing import Callable

from ..poll_records import poll_message_references, poll_record_for_message
from ..protocol import ErrorCode, PollDescriptor, PollOptionDescriptor, PollVotersRequestPayload, ServiceError
from ..state import ConversationRecord, InMemoryState

MAX_POLL_OPTIONS = 12


class PollsService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
        mutation_guard: Callable[[], AbstractContextManager[None]] | None = None,
        close_policy: Callable[[ConversationRecord, dict, str], bool] | None = None,
        commit_message: Callable[[ConversationRecord, dict, int, str, list[str], str], None] | None = None,
        commit_update: Callable[[ConversationRecord, dict], None] | None = None,
        commit_vote: Callable[[ConversationRecord, dict, str, list[int] | None], tuple[str, list[dict]]] | None = None,
    ) -> None:
        self._state = state
        self._clock = clock or time.time
        self._mutation_guard = mutation_guard or state.persistence_guard
        self._close_policy = close_policy
        self._commit_message = commit_message
        self._commit_update = commit_update or (lambda _conversation, _message: self._state.save_runtime_state())
        self._commit_vote = commit_vote
        self._lock = threading.Lock()
        self._deadlines = [
            (record.data["close_at_ms"], record.poll_id)
            for record in self._state.poll_records.values()
            if record.data.get("close_at_ms") and not record.data.get("closed")
        ]
        heapq.heapify(self._deadlines)

    # ---- create ------------------------------------------------------

    def create(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        question: str,
        options: list[str],
        multiple_choice: bool,
        settings: dict | None = None,
        photo_b64: str = "",
    ) -> dict:
        if conversation_id not in self._state.conversations:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        conv = self._state.conversations[conversation_id]
        if sender_user_id not in conv.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        if not isinstance(photo_b64, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if not isinstance(question, str) or type(multiple_choice) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not isinstance(options, list) or len(options) > MAX_POLL_OPTIONS or any(not isinstance(option, str) for option in options):
            raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
        option_photos_b64 = settings.get("option_photos_b64") if isinstance(settings, dict) else None
        explanation_photo = settings.get("explanation_photo_b64", "") if isinstance(settings, dict) else ""
        if option_photos_b64 is not None and (
                not isinstance(option_photos_b64, list) or len(option_photos_b64) != len(options)
                or any(not isinstance(photo, str) for photo in option_photos_b64)):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        option_photos = option_photos_b64 or []
        if not isinstance(explanation_photo, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if (photo_b64 or any(option_photos) or explanation_photo) and self._commit_message is None:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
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
        configuration = self._configuration(settings, len(cleaned_options), multiple_choice, now_ms)
        if explanation_photo and not configuration.get("correct_options"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Only a quiz can include an explanation photo.")
        if configuration.get("public_votes") and conv.effective_peer_kind == "channel":
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Broadcast channel polls are anonymous.")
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
                **configuration,
            },
        }
        with self._mutation_guard(), self._lock:
            if self._commit_message is not None:
                self._commit_message(conv, record, now_ms, photo_b64, option_photos, explanation_photo)
            else:
                conv.messages.append(record)
                try:
                    self._state.save_runtime_state()
                except Exception:
                    conv.messages.remove(record)
                    raise
            if deadline := configuration.get("close_at_ms"):
                heapq.heappush(self._deadlines, (deadline, record["poll_id"]))
        return record

    @staticmethod
    def _configuration(settings: dict | None, count: int, multiple_choice: bool, now: int) -> dict:
        if settings is None:
            return {}
        allowed = {"description", "revoting", "correct_options", "explanation", "close_at_ms", "hide_results",
                   "public_votes", "open_answers", "shuffle_options", "option_photos_b64", "explanation_photo_b64"}
        if not isinstance(settings, dict) or any(key not in allowed for key in settings):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        description = settings.get("description", "")
        explanation = settings.get("explanation", "")
        correct = settings.get("correct_options", [])
        revoting = settings.get("revoting", True)
        close = settings.get("close_at_ms", 0)
        hide = settings.get("hide_results", False)
        public_votes = settings.get("public_votes", False)
        open_answers = settings.get("open_answers", False)
        shuffle_options = settings.get("shuffle_options", False)
        if (not isinstance(description, str) or len(description.encode("utf-16-le", errors="surrogatepass")) > 2048
                or not isinstance(explanation, str) or len(explanation.encode("utf-16-le", errors="surrogatepass")) > 400
                or not isinstance(correct, list) or len(correct) > (count if multiple_choice else 1)
                or any(type(index) is not int or not 0 <= index < count for index in correct)
                or type(revoting) is not bool or type(hide) is not bool or type(close) is not int or type(public_votes) is not bool
                or type(open_answers) is not bool or (open_answers and (not public_votes or correct))
                or type(shuffle_options) is not bool
                or (close != 0 and not now < close <= now + 365 * 86400 * 1000)
                or (hide and not close) or (explanation and not correct)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return {"description": description.strip(), "explanation": explanation.strip(),
                "correct_options": sorted(set(correct)), "revoting": revoting,
                "close_at_ms": close, "hide_results": hide, "public_votes": public_votes, "open_answers": open_answers,
                "shuffle_options": shuffle_options}

    def add_option(self, conversation_id: str, message_id: str, actor: str, text: str) -> dict:
        if not isinstance(conversation_id, str) or not isinstance(message_id, str) or not isinstance(text, str):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        text = text.strip()
        if (not text or len(text.encode("utf-16-le", errors="surrogatepass")) > 200
                or any(ord(char) == 0 or 0xD800 <= ord(char) <= 0xDFFF for char in text)):
            raise ServiceError(ErrorCode.POLL_INVALID_OPTION, "Enter an option of up to 100 characters.")
        with self._mutation_guard(), self._lock:
            message, conversation = self._lookup_poll(conversation_id, message_id, actor)
            poll = message["poll"]
            if self._ended(poll):
                raise ServiceError(ErrorCode.POLL_CLOSED)
            if not poll.get("open_answers") or not self.original_context(message):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "This poll does not accept new options.")
            if len(poll["options"]) >= MAX_POLL_OPTIONS:
                raise ServiceError(ErrorCode.POLL_INVALID_OPTION, "This poll has reached its option limit.")
            if text.casefold() in {option.casefold() for option in poll["options"]}:
                raise ServiceError(ErrorCode.POLL_INVALID_OPTION, "An option with this text already exists.")
            revision = poll["revision"]
            poll["options"].append(text)
            poll["revision"] = revision + 1
            try:
                self._commit_update(conversation, message)
            except Exception as error:
                poll["options"].pop()
                poll["revision"] = revision
                if isinstance(error, ServiceError):
                    raise
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save this option. Try again.") from None
            return deepcopy(message)

    def voters(self, actor: str, request: PollVotersRequestPayload) -> dict:
        if (not isinstance(request.conversation_id, str) or not isinstance(request.message_id, str)
                or type(request.option) is not int or type(request.offset) is not int
                or type(request.limit) is not int or type(request.revision) is not int
                or request.offset < 0 or not 1 <= request.limit <= 100
                or request.revision < 0 or (request.offset and not request.revision)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._mutation_guard(), self._lock:
            message, _ = self._lookup_poll(request.conversation_id, request.message_id, actor)
            poll = message["poll"]
            if not poll.get("public_votes") or (poll.get("hide_results") and not poll["closed"]):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "The voters for this poll are private.")
            if not 0 <= request.option < len(poll["options"]):
                raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
            revision = poll["revision"]
            if request.revision and request.revision != revision:
                raise ServiceError(ErrorCode.POLL_VOTER_LIST_CHANGED, "The poll changed. Reload its voters.")
            selected = sorted(user for user, picks in poll["votes"].items() if request.option in picks)
            page = []
            end = request.offset + request.limit
            for user_id in selected[request.offset:end]:
                profile = self._state.users.get(user_id)
                page.append({"user_id": profile.public_user_id if profile else "",
                             "display_name": profile.public_display_name if profile else "Deleted Account"})
            return {
                "option": request.option, "revision": revision, "voters": page, "total": len(selected),
                "next_offset": end if end < len(selected) else 0,
            }

    # ---- vote --------------------------------------------------------

    def vote(
        self,
        *,
        conversation_id: str,
        message_id: str,
        voter_user_id: str,
        option_indices: list[int],
        activity_changes: list[tuple[str, list[dict]]] | None = None,
    ) -> dict:
        if (not isinstance(option_indices, list) or not 1 <= len(option_indices) <= 12
                or any(type(index) is not int for index in option_indices)):
            raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
        unique = sorted(set(option_indices))
        with self._mutation_guard(), self._lock:
            msg, conversation = self._lookup_poll(conversation_id, message_id, voter_user_id)
            poll = msg["poll"]
            if self._ended(poll):
                raise ServiceError(ErrorCode.POLL_CLOSED)
            opt_count = len(poll["options"])
            if any(i < 0 or i >= opt_count for i in unique) or (not poll["multiple_choice"] and len(unique) != 1):
                raise ServiceError(ErrorCode.POLL_INVALID_OPTION)
            previous = poll["votes"].get(voter_user_id)
            if previous == unique:
                return deepcopy(msg)
            if previous is not None and not poll.get("revoting", True):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "This poll allows one vote per person.")
            revision = poll.get("revision", 0)
            poll["votes"][voter_user_id] = unique
            poll["revision"] = revision + 1
            try:
                if self._commit_vote is not None:
                    activity = self._commit_vote(conversation, msg, voter_user_id, previous)
                    if activity_changes is not None and activity[1]:
                        activity_changes.append(activity)
                else:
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
        with self._mutation_guard(), self._lock:
            msg, conversation = self._lookup_poll(conversation_id, message_id, actor_user_id)
            allowed = (self._close_policy(conversation, msg, actor_user_id)
                       if self._close_policy is not None else
                       self.creator_user_id(msg) == actor_user_id and not msg.get("poll_forwarded"))
            if not allowed:
                raise ServiceError(ErrorCode.POLL_CLOSE_DENIED)
            self._close_locked(conversation, msg)
            return deepcopy(msg)

    def _ended(self, poll: dict) -> bool:
        deadline = poll.get("close_at_ms", 0)
        return poll["closed"] or bool(deadline and deadline <= int(self._clock() * 1000))

    def _close_locked(self, conversation: ConversationRecord, message: dict) -> None:
        poll = message["poll"]
        if poll["closed"]:
            return
        revision = poll.get("revision", 0)
        poll["closed"], poll["revision"] = True, revision + 1
        try:
            self._commit_update(conversation, message)
        except Exception as error:
            poll["closed"], poll["revision"] = False, revision
            if isinstance(error, ServiceError):
                raise
            raise ServiceError(ErrorCode.UNKNOWN, "Could not close this poll. Try again.") from None

    def expire_due(self) -> list[tuple[str, dict]]:
        expired = []
        retry = []
        now = int(self._clock() * 1000)
        with self._mutation_guard(), self._lock:
            while self._deadlines and self._deadlines[0][0] <= now:
                due, identifier = heapq.heappop(self._deadlines)
                record = self._state.poll_records.get(identifier)
                references = poll_message_references(
                    self._state.conversations.values(), {"poll_id": identifier})
                if record is None or record.data.get("closed") or not references:
                    continue
                conversation, message = references[0]
                poll_record_for_message(message, self._state.poll_records)
                conversation_id = conversation.conversation_id
                try:
                    self._close_locked(conversation, message)
                except ServiceError:
                    retry.append((due, identifier))
                    continue
                expired.append((conversation_id, deepcopy(message)))
            for entry in retry:
                heapq.heappush(self._deadlines, entry)
        return expired

    def get(self, conversation_id: str, message_id: str, viewer: str) -> dict:
        with self._mutation_guard(), self._lock:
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
                poll_record_for_message(m, self._state.poll_records)
                if not isinstance(m.get("poll"), dict):
                    raise ServiceError(ErrorCode.NOT_A_POLL)
                return m, conv
        raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)

    def creator_user_id(self, message: dict) -> str:
        record = poll_record_for_message(message, self._state.poll_records)
        return record.creator_user_id if record is not None else message["sender_user_id"]

    @staticmethod
    def original_context(message: dict) -> bool:
        return not (message.get("deleted") or message.get("scheduled")
                    or message.get("poll_forwarded") or any(message.get(name) for name in (
                        "send_request_id", "forwarded_from_name", "forwarded_from_sender_user_id",
                        "forwarded_from_conversation_id", "forwarded_from_message_id",
                        "saved_source_conversation_id", "saved_source_message_id")))

    @staticmethod
    def wire_descriptor(
        message: dict, viewer: str = "", *, creator_user_id: str | None = None,
    ) -> PollDescriptor | None:
        raw = PollsService.descriptor_from_message(message, viewer, creator_user_id=creator_user_id)
        if raw is None:
            return None
        options = [PollOptionDescriptor(**option) for option in raw.pop("options")]
        return PollDescriptor(options=options, **raw)

    @staticmethod
    def option_order(message_id: str, viewer: str, option_count: int) -> list[int] | None:
        if not viewer:
            return None
        seed = f"{message_id}\0{viewer}\0".encode("utf-8")
        return sorted(range(option_count), key=lambda index: hashlib.sha256(seed + bytes([index])).digest())

    @staticmethod
    def reveals_feedback(message: dict, viewer: str, *, creator_user_id: str | None = None) -> bool:
        poll = message["poll"]
        creator = message["sender_user_id"] if creator_user_id is None else creator_user_id
        return poll["closed"] or bool(viewer and (viewer in poll.get("votes", {}) or viewer == creator))

    @staticmethod
    def descriptor_from_message(
        message: dict, viewer: str = "", *, creator_user_id: str | None = None,
    ) -> dict | None:
        """Build the wire-shape PollDescriptor (as a dict) for clients.
        Returns None for non-poll messages so MessageDescriptor can leave
        the field as None."""
        poll = message.get("poll")
        if not isinstance(poll, dict) or message.get("deleted") or message.get("scheduled"):
            return None
        votes = poll.get("votes", {}).copy()
        available = not poll.get("hide_results", False) or poll["closed"]
        correct = poll.get("correct_options", [])
        shuffle_options = bool(poll.get("shuffle_options", False))
        creator = message["sender_user_id"] if creator_user_id is None else creator_user_id
        reveal_quiz = PollsService.reveals_feedback(message, viewer, creator_user_id=creator)
        tallies = [0] * len(poll.get("options", []))
        photos = poll.get("option_photo_ids", ())
        for picks in votes.values() if available else ():
            for idx in picks:
                if 0 <= idx < len(tallies):
                    tallies[idx] += 1
        return {
            "options": [
                {"text": text, "vote_count": tallies[i]}
                for i, text in enumerate(poll.get("options", []))
            ],
            "can_close": bool(viewer and viewer == creator and not poll["closed"]),
            "can_add_option": False,
            "multiple_choice": bool(poll.get("multiple_choice", False)),
            "closed": bool(poll.get("closed", False)),
            "total_voters": len(votes) if available else 0,
            "revision": int(poll.get("revision", 0)),
            "my_choices": list(votes.get(viewer, ())) if viewer else None,
            "description": str(poll.get("description", "")),
            "revoting": bool(poll.get("revoting", True)),
            "close_at_ms": int(poll.get("close_at_ms", 0)),
            "results_hidden": not available,
            "quiz": bool(correct),
            "correct_options": list(correct) if reveal_quiz else [],
            "explanation": str(poll.get("explanation", "")) if reveal_quiz else "",
            "explanation_photo_id": str(poll.get("explanation_photo_id", "")) if reveal_quiz else "",
            "public_votes": bool(poll.get("public_votes", False)),
            "open_answers": bool(poll.get("open_answers", False)),
            "shuffle_options": shuffle_options,
            "option_order": PollsService.option_order(message.get("poll_id", message["message_id"]), viewer, len(tallies))
            if shuffle_options and viewer != creator else None,
            "option_photo_ids": [photos[i] if i < len(photos) else "" for i in range(len(tallies))]
            if photos else None,
        }

    def describe(self) -> str:
        n = sum(
            1
            for c in self._state.conversations.values()
            for m in c.messages
            if isinstance(m.get("poll"), dict)
        )
        return f"polls service tracks {n} polls across conversations"
