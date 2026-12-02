"""Session-bound live conference ringing; credentials never leave the service."""
from __future__ import annotations

from typing import TYPE_CHECKING, Callable
from uuid import uuid4

from ..conference import ConferenceInviteRecord
from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState

if TYPE_CHECKING:
    from .conference import ConferenceService

RING_TIMEOUT_MS = 45_000
TERMINAL_RETENTION_MS = 300_000


class ConferenceInvitationService:
    def __init__(self, state: InMemoryState, conference: ConferenceService, *, clock: Callable[[], float]):
        self._state = state
        self._conference = conference
        self._clock = clock
        self._changes: list[dict] = []

    def prepare(self, caller: str, session_id: str, conference_id: str,
                invited: list[str], video_users: list[str] | tuple[str, ...]) -> list[ConferenceInviteRecord]:
        if (not isinstance(video_users, (list, tuple)) or any(not isinstance(user, str) for user in video_users)
                or len(set(video_users)) != len(video_users) or not set(video_users).issubset(invited)):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose valid video call participants.")
        now_ms = self._now_ms()
        return [ConferenceInviteRecord(
            invitation_id=f"conference_invitation_{uuid4().hex}", conference_id=conference_id,
            caller_user_id=caller, caller_name=self._state.users[caller].public_display_name,
            caller_session_id=session_id, callee_user_id=user, created_at_ms=now_ms,
            expires_at_ms=now_ms + RING_TIMEOUT_MS, video=user in video_users,
            other_participants=tuple(
                (participant, self._state.users[participant].public_display_name)
                for participant in (caller, *invited) if participant != user
            ),
        ) for user in invited]

    def publish(self, records: list[ConferenceInviteRecord]) -> None:
        for record in records:
            self._state.conference_invitations[record.invitation_id] = record
            self._changes.append(self.view(record))

    def pending(self, actor: str, session_id: str) -> list[dict]:
        self.expire()
        return [self.view(record, session_id) for record in self._state.conference_invitations.values()
                if record.callee_user_id == actor and record.state == "ringing"]

    def get(self, actor: str, session_id: str, invitation_id: str) -> dict:
        self.expire()
        return self.view(self._lookup(actor, invitation_id), session_id)

    def accept(self, actor: str, session_id: str, invitation_id: str) -> dict:
        self.expire()
        record = self._lookup(actor, invitation_id)
        if actor != record.callee_user_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state == "accepted":
            room = self._state.conference_rooms.get(record.conference_id)
            member = room.members.get(actor) if room else None
            if record.accepted_session_id != session_id or member is None or member.session_id != session_id:
                raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        elif record.state != "ringing":
            raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        return self._conference.join(actor, session_id, record.conference_id, "")

    def decline(self, actor: str, session_id: str, invitation_id: str, reason: str) -> dict:
        self.expire()
        record = self._lookup(actor, invitation_id)
        if actor != record.callee_user_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if reason not in ("declined", "busy"):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        if record.state != "ringing":
            raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        self._finish(record, "declined", reason)
        return self.view(record, session_id)

    def joined(self, actor: str, session_id: str, conference_id: str) -> None:
        for record in self._state.conference_invitations.values():
            if record.conference_id == conference_id and record.callee_user_id == actor and record.state == "ringing":
                record.accepted_session_id = session_id
                self._finish(record, "accepted", "answered")

    def cancel_room(self, conference_id: str) -> None:
        for record in self._state.conference_invitations.values():
            if record.conference_id == conference_id and record.state == "ringing":
                self._finish(record, "canceled", "conference_ended")

    def pending_users(self, conference_id: str) -> list[str]:
        return sorted({record.callee_user_id for record in self._state.conference_invitations.values()
                       if record.conference_id == conference_id and record.state == "ringing"})

    def expire(self) -> None:
        now_ms = self._now_ms()
        for invitation_id, record in list(self._state.conference_invitations.items()):
            if record.state != "ringing":
                if now_ms - record.finished_at_ms >= TERMINAL_RETENTION_MS:
                    self._state.conference_invitations.pop(invitation_id, None)
                continue
            if now_ms >= record.expires_at_ms:
                self._finish(record, "missed", "ring_timeout")
            elif not self._caller_active(record):
                self._finish(record, "canceled", "caller_unavailable")

    def drain_changes(self) -> list[dict]:
        changes, self._changes = self._changes, []
        return changes

    def accepted_here(self, invitation_id: str, session_id: str) -> bool:
        record = self._state.conference_invitations.get(invitation_id)
        return bool(record and record.state == "accepted" and record.accepted_session_id == session_id)

    @staticmethod
    def view(record: ConferenceInviteRecord, session_id: str = "") -> dict:
        return {
            "invitation_id": record.invitation_id, "conference_id": record.conference_id,
            "caller_user_id": record.caller_user_id, "caller_name": record.caller_name,
            "callee_user_id": record.callee_user_id, "created_at_ms": record.created_at_ms,
            "expires_at_ms": record.expires_at_ms, "video": record.video,
            "state": record.state, "detail": record.detail,
            "accepted_here": bool(session_id and record.accepted_session_id == session_id),
            "other_participants": [
                {"user_id": user_id, "display_name": name}
                for user_id, name in record.other_participants
            ],
        }

    def _lookup(self, actor: str, invitation_id: str) -> ConferenceInviteRecord:
        record = self._state.conference_invitations.get(invitation_id) if isinstance(invitation_id, str) else None
        if record is None:
            raise ServiceError(ErrorCode.UNKNOWN_CALL)
        if actor not in (record.caller_user_id, record.callee_user_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        return record

    def _caller_active(self, record: ConferenceInviteRecord) -> bool:
        conference = self._state.conferences.get(record.conference_id)
        if conference is None or conference.ended or record.callee_user_id not in self._state.users:
            return False
        if not self._conference.member_session_active(
                record.conference_id, record.caller_user_id, record.caller_session_id):
            return False
        for first, second in ((record.caller_user_id, record.callee_user_id),
                              (record.callee_user_id, record.caller_user_id)):
            if any(item.target_user_id == second for item in self._state.blocked_users.get(first, ())):
                return False
        return True

    def _finish(self, record: ConferenceInviteRecord, state: str, detail: str) -> None:
        record.state = state
        record.detail = detail
        record.finished_at_ms = self._now_ms()
        self._changes.append(self.view(record))

    def _now_ms(self) -> int:
        return int(self._clock() * 1000)
