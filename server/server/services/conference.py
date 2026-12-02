"""Authenticated conference membership and revocable, durable call invitations.

This control plane does not advertise media availability. A participant must
also negotiate the conference media transport before presenting a live call.
"""
from __future__ import annotations

import hashlib
import time
from dataclasses import replace
from secrets import compare_digest, token_urlsafe
from typing import Callable
from uuid import uuid4

from ..conference import ConferenceMember, ConferenceRecord, ConferenceRoom
from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState
from .people_privacy import PeoplePrivacy


MAX_CONFERENCE_PARTICIPANTS = 16
MAX_OWNED_CONFERENCES = 32


class ConferenceService:
    def __init__(self, state: InMemoryState, *, clock: Callable[[], float] = time.time):
        self._state = state
        self._clock = clock
        self._privacy = PeoplePrivacy(
            state, "call_privacy", ErrorCode.CALL_PRIVACY_CONFLICT, "call privacy",
        )

    def create(self, actor_user_id: str, session_id: str, title: str,
               invited_user_ids: list[str]) -> dict:
        session = self._session(actor_user_id, session_id)
        if (not isinstance(title, str) or len(title) > 128
                or any(ord(character) < 32 or 0xD800 <= ord(character) <= 0xDFFF for character in title)
                or not isinstance(invited_user_ids, list)
                or len(invited_user_ids) >= MAX_CONFERENCE_PARTICIPANTS
                or any(not isinstance(user_id, str) for user_id in invited_user_ids)
                or len(set(invited_user_ids)) != len(invited_user_ids)
                or actor_user_id in invited_user_ids):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose valid call participants.")
        for user_id in invited_user_ids:
            self._require_invitable(actor_user_id, user_id)
        owned = sum(record.owner_user_id == actor_user_id and not record.ended
                    for record in self._state.conferences.values())
        if owned >= MAX_OWNED_CONFERENCES:
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE, "End an existing conference first.")
        token = token_urlsafe(32)
        record = ConferenceRecord(
            conference_id=f"conference_{uuid4().hex}", owner_user_id=actor_user_id,
            title=title.strip(), invited_user_ids=list(invited_user_ids),
            created_at_ms=self._now_ms(), link_hash=self._hash_token(token),
        )
        self._state.conferences[record.conference_id] = record
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.conferences.pop(record.conference_id, None)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not create the call. Try again.") from None
        self._state.conference_rooms[record.conference_id] = ConferenceRoom(members={
            actor_user_id: ConferenceMember(
                actor_user_id, session.device_id, session_id, self._now_ms(),
            ),
        })
        return {**self._view(record), "link_token": token}

    def join(self, actor_user_id: str, session_id: str, conference_id: str,
             link_token: str) -> dict:
        session = self._session(actor_user_id, session_id)
        record = self._lookup(conference_id)
        invited = actor_user_id == record.owner_user_id or actor_user_id in record.invited_user_ids
        if (not isinstance(link_token, str) or len(link_token) > 128
                or not link_token.isascii()):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if not invited and (not link_token or not record.link_hash or not compare_digest(
                record.link_hash, self._hash_token(link_token))):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.ended:
            raise ServiceError(ErrorCode.CALL_ALREADY_TERMINAL)
        # A link does not bypass either participant's block list. Joining is
        # explicit consent; call-invite privacy applies when selecting invitees.
        if actor_user_id != record.owner_user_id:
            self._require_unblocked(record.owner_user_id, actor_user_id)
        room = self._room(record)
        for user_id in room.members:
            if user_id != actor_user_id:
                self._require_unblocked(user_id, actor_user_id)
        current = room.members.get(actor_user_id)
        if current is not None and current.session_id != session_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED, "Leave the call on your other device first.")
        if current is None and len(room.members) >= MAX_CONFERENCE_PARTICIPANTS:
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE, "This call is full.")
        if current is None:
            room.members[actor_user_id] = ConferenceMember(
                actor_user_id, session.device_id, session_id, self._now_ms(),
            )
        return self._view(record)

    def get(self, actor_user_id: str, conference_id: str) -> dict:
        record = self._lookup(conference_id)
        self._require_visible(record, actor_user_id)
        return self._view(record)

    def leave(self, actor_user_id: str, session_id: str, conference_id: str) -> dict:
        record = self._lookup(conference_id)
        self._require_visible(record, actor_user_id)
        room = self._room(record)
        member = room.members.get(actor_user_id)
        if member is not None:
            if member.session_id != session_id:
                raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
            room.members.pop(actor_user_id)
        return self._view(record)

    def control(self, actor_user_id: str, conference_id: str, revision: int,
                *, end: bool) -> dict:
        record = self._lookup(conference_id)
        if record.owner_user_id != actor_user_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if type(revision) is not int or revision != record.revision or revision >= (1 << 53) - 1:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Refresh the call and try again.")
        if record.ended:
            raise ServiceError(ErrorCode.CALL_ALREADY_TERMINAL)
        updated = replace(record, revision=record.revision + 1, link_hash="", ended=end)
        self._state.conferences[conference_id] = updated
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.conferences[conference_id] = record
            raise ServiceError(ErrorCode.UNKNOWN, "Could not update the call. Try again.") from None
        if end:
            self._state.conference_rooms.pop(conference_id, None)
        return self._view(updated)

    def _lookup(self, conference_id: str) -> ConferenceRecord:
        if not isinstance(conference_id, str):
            raise ServiceError(ErrorCode.UNKNOWN_CALL)
        record = self._state.conferences.get(conference_id)
        if record is None:
            raise ServiceError(ErrorCode.UNKNOWN_CALL)
        return record

    def _session(self, user_id: str, session_id: str):
        session = self._state.sessions.get(session_id)
        if session is None or session.user_id != user_id:
            raise ServiceError(ErrorCode.INVALID_SESSION)
        return session

    def _room(self, record: ConferenceRecord) -> ConferenceRoom:
        if record.ended:
            return ConferenceRoom()
        room = self._state.conference_rooms.setdefault(record.conference_id, ConferenceRoom())
        for user_id, member in list(room.members.items()):
            session = self._state.sessions.get(member.session_id)
            if (session is None or session.user_id != user_id
                    or session.device_id != member.device_id):
                room.members.pop(user_id)
        return room

    def _require_visible(self, record: ConferenceRecord, user_id: str) -> None:
        if (user_id != record.owner_user_id and user_id not in record.invited_user_ids
                and user_id not in self._room(record).members):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)

    def _require_unblocked(self, caller: str, callee: str) -> None:
        if callee not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        for owner, peer in ((caller, callee), (callee, caller)):
            if any(entry.target_user_id == peer for entry in self._state.blocked_users.get(owner, ())):
                raise ServiceError(ErrorCode.BLOCKED_BY_RECIPIENT)

    def _require_invitable(self, caller: str, callee: str) -> None:
        self._require_unblocked(caller, callee)
        if not self._privacy.shares(callee, caller):
            raise ServiceError(ErrorCode.CALLS_RESTRICTED)

    def _view(self, record: ConferenceRecord) -> dict:
        room = self._room(record)
        return {
            "conference_id": record.conference_id, "owner_user_id": record.owner_user_id,
            "title": record.title, "invited_user_ids": list(record.invited_user_ids),
            "created_at_ms": record.created_at_ms, "revision": record.revision,
            "ended": record.ended, "link_available": bool(record.link_hash),
            "media_available": False,
            "participants": [
                {"user_id": member.user_id, "device_id": member.device_id,
                 "joined_at_ms": member.joined_at_ms}
                for member in sorted(room.members.values(), key=lambda member: member.user_id)
            ],
        }

    def _now_ms(self) -> int:
        return int(self._clock() * 1000)

    @staticmethod
    def _hash_token(token: str) -> str:
        return hashlib.sha256(token.encode("utf-8")).hexdigest()
