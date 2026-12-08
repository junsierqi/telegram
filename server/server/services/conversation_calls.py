"""Conversation-authorized calls over the existing conference transport."""
from __future__ import annotations

import base64
import binascii
import hashlib
import json
import re
from collections.abc import Iterator
from contextlib import contextmanager
from typing import TYPE_CHECKING

from ..conference import ConferenceRecord
from ..protocol import (
    ConversationCallRequestPayload,
    ErrorCode,
    MessageType,
    ServiceError,
)
from ..state import ConversationRecord, InMemoryState
from .conference import ConferenceService

if TYPE_CHECKING:
    from .chat import ChatService

_PAGE_SIZE = 50
_MAX_REVISION = (1 << 53) - 1
_MEMBERSHIP_CHANGES = frozenset(operation.value for operation in (
    MessageType.ACCOUNT_DELETE_REQUEST, MessageType.DEVICE_REVOKE_REQUEST,
    MessageType.DEVICE_TRUST_UPDATE_REQUEST, MessageType.EMAIL_PASSWORD_RESET_REQUEST,
    MessageType.CONVERSATION_ADD_PARTICIPANT, MessageType.CONVERSATION_REMOVE_PARTICIPANT,
    MessageType.CONVERSATION_LEAVE_REQUEST, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST,
    MessageType.GROUP_PROFILE_UPDATE_REQUEST, MessageType.CHANNEL_PROFILE_UPDATE_REQUEST,
    MessageType.CHANNEL_DELETE_REQUEST, MessageType.CHANNEL_JOIN_REQUEST,
    MessageType.INVITE_LINK_REDEEM_REQUEST, MessageType.JOIN_REQUEST_RESOLVE_REQUEST,
))


def changes_conversation_calls(operation: object) -> bool:
    return isinstance(operation, str) and (
        operation.startswith(("conference_", "conversation_call")) or operation in _MEMBERSHIP_CHANGES
    )


class ConversationCallsService:
    def __init__(self, state: InMemoryState, chat: ChatService, conference: ConferenceService):
        self._state = state
        self._chat = chat
        self._conference = conference

    def _active(self, conversation_id: str) -> ConferenceRecord | None:
        records = [record for record in self._state.conferences.values()
                   if record.conversation_id == conversation_id and not record.ended]
        if len(records) > 1:
            raise ServiceError(ErrorCode.UNKNOWN, "Active call data is inconsistent. Refresh this chat.")
        return records[0] if records else None

    def _summary(self, record: ConferenceRecord, conversation: ConversationRecord, viewer: str) -> dict:
        room = self._state.conference_rooms.get(record.conference_id)
        return {
            "conversation_id": conversation.conversation_id, "conference_id": record.conference_id,
            "title": conversation.title, "peer_kind": conversation.effective_peer_kind,
            "revision": record.revision, "participant_count": len(room.members) if room else 0,
            "can_manage": conversation.roles.get(viewer) in {"owner", "admin"},
        }

    def _projection(self) -> dict[str, frozenset[tuple]]:
        # Do not prune here: maintenance must compare expired old membership
        # with the actual post-prune state, rather than erase it before capture.
        result: dict[str, set[tuple]] = {}
        with self._state.calls_lock, self._chat.conversation_membership_guard():
            for record in self._state.conferences.values():
                if not record.conversation_id or record.ended:
                    continue
                conversation = self._state.conversations.get(record.conversation_id)
                if conversation is None or conversation.effective_peer_kind not in {"group", "channel"}:
                    continue
                for viewer in conversation.participant_user_ids:
                    if viewer in self._state.users:
                        summary = self._summary(record, conversation, viewer)
                        result.setdefault(viewer, set()).add(tuple(summary.values()))
        return {viewer: frozenset(rows) for viewer, rows in result.items()}

    @contextmanager
    def track_changes(self) -> Iterator[set[str]]:
        before = self._projection()
        changed: set[str] = set()
        yield changed
        with self._state.calls_lock, self._chat.conversation_membership_guard():
            for record in tuple(self._state.conferences.values()):
                if record.conversation_id:
                    self._conference._room(record)
        after = self._projection()
        changed.update(viewer for viewer in before.keys() | after.keys()
                       if viewer in self._state.users and before.get(viewer) != after.get(viewer))

    def list(self, viewer: str, before: str) -> dict:
        if not isinstance(before, str) or len(before) > 1024:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.calls_lock, self._chat.conversation_membership_guard():
            rows = []
            for record in self._state.conferences.values():
                if not record.conversation_id or record.ended:
                    continue
                conversation = self._state.conversations.get(record.conversation_id)
                if (conversation is None or viewer not in conversation.participant_user_ids
                        or conversation.effective_peer_kind not in {"group", "channel"}):
                    continue
                self._conference._room(record)
                rows.append(self._summary(record, conversation, viewer))
            rows.sort(key=lambda row: row["conversation_id"])
            if len({row["conversation_id"] for row in rows}) != len(rows):
                raise ServiceError(ErrorCode.UNKNOWN, "Active call data is inconsistent. Refresh this chat.")
            if before:
                try:
                    decoded = base64.b64decode(before + "=" * (-len(before) % 4), altchars=b"-_", validate=True)
                    cursor = json.loads(decoded)
                    if (not isinstance(cursor, dict) or set(cursor) != {"user_id", "after"}
                            or cursor["user_id"] != viewer or not isinstance(cursor["after"], str)):
                        raise ValueError("Invalid call cursor")
                    position = next(index for index, row in enumerate(rows)
                                    if row["conversation_id"] == cursor["after"])
                except (ValueError, UnicodeError, binascii.Error, StopIteration):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Call list changed. Refresh it.") from None
                rows = rows[position + 1:]
            page = rows[:_PAGE_SIZE]
            cursor = ""
            if len(rows) > len(page):
                data = json.dumps({"user_id": viewer, "after": page[-1]["conversation_id"]},
                                  separators=(",", ":")).encode("utf-8")
                cursor = base64.urlsafe_b64encode(data).decode("ascii").rstrip("=")
            return {"calls": page, "next_before": cursor}

    def _describe(self, viewer: str, session_id: str, conversation: ConversationRecord,
                  record: ConferenceRecord | None) -> dict:
        manage = conversation.roles.get(viewer) in {"owner", "admin"}
        call = None
        if record is not None:
            call = self._conference.state_for_session(
                self._conference.get(viewer, record.conference_id), viewer, session_id,
            )
        return {
            "conversation_id": conversation.conversation_id,
            "can_start": manage and self._active(conversation.conversation_id) is None,
            "can_manage": manage, "call": call,
        }

    def operate(self, viewer: str, session_id: str, request: ConversationCallRequestPayload) -> dict:
        if (not isinstance(request.conversation_id, str) or not request.conversation_id
                or len(request.conversation_id) > 256 or not isinstance(request.operation, str)
                or request.operation not in {"get", "start", "join", "end"}
                or not isinstance(request.conference_id, str) or not isinstance(request.send_key, str)
                or type(request.revision) is not int or not 0 <= request.revision <= _MAX_REVISION):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if request.operation == "start":
            if not re.fullmatch(r"[0-9a-f]{32}", request.send_key) or request.conference_id or request.revision:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        elif request.send_key:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if request.operation in {"join", "end"}:
            if not re.fullmatch(r"conference_[0-9a-f]{32}", request.conference_id):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            if (request.operation == "end" and request.revision == 0
                    or request.operation == "join" and request.revision != 0):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        elif request.conference_id or request.revision:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.calls_lock, self._chat.conversation_membership_guard():
            self._conference._session(viewer, session_id)
            conversation = self._conference.conversation_member(request.conversation_id, viewer)
            active = self._active(request.conversation_id)
            if request.operation == "get":
                return self._describe(viewer, session_id, conversation, active)
            if request.operation in {"start", "end"} and conversation.roles.get(viewer) not in {"owner", "admin"}:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if request.operation == "start":
                digest = hashlib.sha256(request.send_key.encode("ascii")).hexdigest()
                previous = [record for record in self._state.conferences.values()
                            if record.conversation_id == request.conversation_id
                            and record.owner_user_id == viewer and record.start_key_hash == digest]
                if len(previous) > 1:
                    raise ServiceError(ErrorCode.UNKNOWN, "Call creation data is inconsistent.")
                if previous:
                    record = previous[0]
                    if not record.ended:
                        self._conference.join(viewer, session_id, record.conference_id, "")
                else:
                    if active is not None:
                        raise ServiceError(ErrorCode.CONVERSATION_CALL_ALREADY_ACTIVE)
                    result = self._conference.create(
                        viewer, session_id, conversation.title or "Group call", [],
                        conversation_id=request.conversation_id, start_key_hash=digest,
                    )
                    record = self._state.conferences[result["conference_id"]]
                return self._describe(viewer, session_id, conversation, record)
            record = self._state.conferences.get(request.conference_id)
            if record is None or record.conversation_id != request.conversation_id:
                raise ServiceError(ErrorCode.UNKNOWN_CALL)
            if request.operation == "join":
                self._conference.join(viewer, session_id, record.conference_id, "")
            elif not record.ended:
                self._conference.control(viewer, record.conference_id, request.revision, end=True)
                record = self._state.conferences[record.conference_id]
            return self._describe(viewer, session_id, conversation, record)
