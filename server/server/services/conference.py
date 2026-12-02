"""Authenticated conference membership and revocable, durable call invitations.

Relay configuration alone does not establish media readiness. A participant
must negotiate the conference media transport before presenting a live call.
"""
from __future__ import annotations

import hashlib
import time
from dataclasses import replace
from secrets import compare_digest, token_urlsafe
from typing import Callable
from uuid import uuid4

from ..conference import ConferenceMediaRoute, ConferenceMember, ConferenceRecord, ConferenceRoom
from ..media_crypto import generate_key_b64
from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState
from .people_privacy import PeoplePrivacy
from .conference_invitation import ConferenceInvitationService


MAX_CONFERENCE_PARTICIPANTS = 16
MAX_ACTIVE_CONFERENCES_PER_OWNER = 32
MEMBERSHIP_TTL_MS = 45_000


class ConferenceService:
    def __init__(self, state: InMemoryState, *, clock: Callable[[], float] = time.time,
                 relay_endpoint: str = "",
                 membership_clock: Callable[[], float] = time.monotonic):
        self._state = state
        self._clock = clock
        self._relay_endpoint = relay_endpoint
        self._membership_clock = membership_clock
        self._expired_members: dict[str, set[str]] = {}
        self.invitations = ConferenceInvitationService(state, self, clock=clock)
        self._privacy = PeoplePrivacy(
            state, "call_privacy", ErrorCode.CALL_PRIVACY_CONFLICT, "call privacy",
        )

    def create(self, actor_user_id: str, session_id: str, title: str,
               invited_user_ids: list[str], *, join_creator: bool = True,
               video_user_ids: list[str] | tuple[str, ...] = ()) -> dict:
        session = self._session(actor_user_id, session_id)
        if (type(join_creator) is not bool or not isinstance(title, str) or len(title) > 128
                or any(ord(character) < 32 or 0xD800 <= ord(character) <= 0xDFFF for character in title)
                or not isinstance(invited_user_ids, list)
                or len(invited_user_ids) >= MAX_CONFERENCE_PARTICIPANTS
                or any(not isinstance(user_id, str) for user_id in invited_user_ids)
                or len(set(invited_user_ids)) != len(invited_user_ids)
                or actor_user_id in invited_user_ids):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose valid call participants.")
        for user_id in invited_user_ids:
            self._require_invitable(actor_user_id, user_id)
        if join_creator:
            self._require_room_capacity(actor_user_id)
        token = token_urlsafe(32)
        record = ConferenceRecord(
            conference_id=f"conference_{uuid4().hex}", owner_user_id=actor_user_id,
            title=title.strip(), invited_user_ids=list(invited_user_ids),
            created_at_ms=self._now_ms(), link_hash=self._hash_token(token),
        )
        invitations = self.invitations.prepare(
            actor_user_id, session_id, record.conference_id, invited_user_ids, video_user_ids,
        )
        if not join_creator and video_user_ids:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        self._state.conferences[record.conference_id] = record
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.conferences.pop(record.conference_id, None)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not create the call. Try again.") from None
        if join_creator:
            self._state.conference_rooms[record.conference_id] = ConferenceRoom(members={
                actor_user_id: ConferenceMember(
                    actor_user_id, session.device_id, session_id, self._now_ms(),
                ),
            }, member_deadlines_ms={actor_user_id: self._deadline_ms()})
            self.invitations.publish(invitations)
        return {**self._view(record), "link_token": token}

    def join(self, actor_user_id: str, session_id: str, conference_id: str,
             link_token: str) -> dict:
        session = self._session(actor_user_id, session_id)
        self.invitations.expire()
        record = self._lookup(conference_id)
        room = self._require_join_access(record, actor_user_id, link_token, session_id=session_id)
        current = room.members.get(actor_user_id)
        if current is not None and current.session_id != session_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED, "Leave the call on your other device first.")
        if current is None and len(room.members) >= MAX_CONFERENCE_PARTICIPANTS:
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE, "This call is full.")
        if not room.members:
            self._require_room_capacity(record.owner_user_id)
        if current is None:
            room.members[actor_user_id] = ConferenceMember(
                actor_user_id, session.device_id, session_id, self._now_ms(),
            )
        room.member_deadlines_ms[actor_user_id] = self._deadline_ms()
        self._state.conference_rooms[conference_id] = room
        self.invitations.joined(actor_user_id, session_id, conference_id)
        return self._view(record)

    def update_media_state(self, actor_user_id: str, session_id: str, conference_id: str,
                          media_sequence: int, muted: bool, camera_enabled: bool) -> dict:
        self._session(actor_user_id, session_id)
        if (type(media_sequence) is not int or not 1 <= media_sequence <= (1 << 53) - 1
                or type(muted) is not bool or type(camera_enabled) is not bool):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid call media state.")
        record = self._lookup(conference_id)
        if record.ended:
            raise ServiceError(ErrorCode.CALL_ALREADY_TERMINAL)
        room = self._room(record)
        member = room.members.get(actor_user_id)
        if member is None or member.session_id != session_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if (media_sequence < member.media_sequence
                or (media_sequence == member.media_sequence
                    and (muted != member.muted or camera_enabled != member.camera_enabled))):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Refresh your call media state and try again.")
        member.media_sequence = media_sequence
        member.muted = muted
        member.camera_enabled = camera_enabled
        room.member_deadlines_ms[actor_user_id] = self._deadline_ms()
        return self._view(record)

    def preview(self, actor_user_id: str, conference_id: str, link_token: str) -> dict:
        record = self._lookup(conference_id)
        room = self._require_join_access(record, actor_user_id, link_token)
        return {
            "conference_id": record.conference_id, "title": record.title,
            "owner_user_id": record.owner_user_id,
            "owner_display_name": self._state.users[record.owner_user_id].display_name,
            "participant_count": len(room.members),
            "participants": [
                {"user_id": member.user_id,
                 "display_name": self._state.users[member.user_id].display_name}
                for member in list(room.members.values())[:3]
            ],
            "media_available": bool(self._relay_endpoint),
        }

    def _require_join_access(self, record: ConferenceRecord, actor_user_id: str,
                             link_token: str, *, session_id: str = "") -> ConferenceRoom:
        invited = actor_user_id == record.owner_user_id or actor_user_id in record.invited_user_ids
        if (not isinstance(link_token, str) or len(link_token) > 128
                or not link_token.isascii()):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        current = self._room(record).members.get(actor_user_id) if session_id else None
        joined_here = current is not None and current.session_id == session_id
        if not invited and not joined_here and (not link_token or not record.link_hash or not compare_digest(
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
        return room

    def get(self, actor_user_id: str, conference_id: str, *, session_id: str = "") -> dict:
        record = self._lookup(conference_id)
        self._require_visible(record, actor_user_id)
        room = self._room(record)
        member = room.members.get(actor_user_id)
        if member is not None and member.session_id == session_id:
            self._session(actor_user_id, session_id)
            room.member_deadlines_ms[actor_user_id] = self._deadline_ms()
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
            room.member_deadlines_ms.pop(actor_user_id, None)
        return self._view(record)

    def control(self, actor_user_id: str, conference_id: str, revision: int,
                *, end: bool, rotate_link: bool = False) -> dict:
        record = self._lookup(conference_id)
        if record.owner_user_id != actor_user_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if type(revision) is not int or revision != record.revision or revision >= (1 << 53) - 1:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Refresh the call and try again.")
        if record.ended:
            raise ServiceError(ErrorCode.CALL_ALREADY_TERMINAL)
        token = token_urlsafe(32) if rotate_link else ""
        updated = replace(
            record, revision=record.revision + 1,
            link_hash=self._hash_token(token) if token else "", ended=end,
        )
        self._state.conferences[conference_id] = updated
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.conferences[conference_id] = record
            raise ServiceError(ErrorCode.UNKNOWN, "Could not update the call. Try again.") from None
        if end:
            self.invitations.cancel_room(conference_id)
            room = self._state.conference_rooms.get(conference_id)
            if room is not None:
                for route_id in room.routes.values():
                    self._state.conference_media_routes.pop(route_id, None)
            self._state.conference_rooms.pop(conference_id, None)
        result = self._view(updated)
        if token:
            result["link_token"] = token
        return result

    def rendezvous(self, actor_user_id: str, session_id: str, conference_id: str,
                   *, restart_media: bool = False) -> dict:
        if type(restart_media) is not bool:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        self._session(actor_user_id, session_id)
        record = self._lookup(conference_id)
        room = self._room(record)
        member = room.members.get(actor_user_id)
        if member is None or member.session_id != session_id:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if not self._relay_endpoint:
            raise ServiceError(ErrorCode.CALL_MEDIA_UNAVAILABLE)
        room.member_deadlines_ms[actor_user_id] = self._deadline_ms()
        peers = []
        for peer in sorted(room.members.values(), key=lambda peer: peer.user_id):
            if peer.user_id == actor_user_id:
                continue
            pair = tuple(sorted((actor_user_id, peer.user_id)))
            route_id = room.routes.get(pair)
            route = self._state.conference_media_routes.get(route_id) if route_id else None
            if route is not None and restart_media:
                self._state.conference_media_routes.pop(route.route_id)
                room.routes.pop(pair)
                route = None
            if route is None:
                route_id = f"conference_{uuid4().hex}"
                route = ConferenceMediaRoute(
                    route_id, conference_id, room.members[pair[0]], room.members[pair[1]],
                    generate_key_b64(), token_urlsafe(24), token_urlsafe(24),
                )
                self._state.conference_media_routes[route_id] = route
                room.routes[pair] = route_id
            first = actor_user_id == route.first.user_id
            own_side, peer_side = ("a", "b") if first else ("b", "a")
            peers.append({
                "peer_user_id": peer.user_id, "route_id": route.route_id,
                "relay_endpoint": self._relay_endpoint, "relay_key_b64": route.key_b64,
                "relay_sender_id": f"call-media-{route.route_id}-{own_side}",
                "relay_recipient_id": f"call-media-{route.route_id}-{peer_side}",
                "relay_registration": route.first_registration if first else route.second_registration,
            })
        return {"conference_id": conference_id, "peers": peers}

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
        room = self._state.conference_rooms.get(record.conference_id)
        if room is None:
            return ConferenceRoom()
        now_ms = int(self._membership_clock() * 1000)
        for user_id, member in list(room.members.items()):
            session = self._state.sessions.get(member.session_id)
            if (session is None or session.user_id != user_id
                    or session.device_id != member.device_id
                    or room.member_deadlines_ms.get(user_id, 0) <= now_ms):
                room.members.pop(user_id)
                room.member_deadlines_ms.pop(user_id, None)
                self._expired_members.setdefault(record.conference_id, set()).add(user_id)
        for pair, route_id in list(room.routes.items()):
            route = self._state.conference_media_routes.get(route_id)
            if (route is None or room.members.get(pair[0]) != route.first
                    or room.members.get(pair[1]) != route.second):
                room.routes.pop(pair)
                self._state.conference_media_routes.pop(route_id, None)
        if not room.members:
            self._state.conference_rooms.pop(record.conference_id, None)
        return room

    def expire_members(self) -> list[tuple[dict, set[str]]]:
        for conference_id in list(self._state.conference_rooms):
            record = self._state.conferences.get(conference_id)
            if record is not None:
                self._room(record)
        changes: list[tuple[dict, set[str]]] = []
        expired, self._expired_members = self._expired_members, {}
        for conference_id, users in expired.items():
            record = self._state.conferences.get(conference_id)
            if record is not None and not record.ended:
                changes.append((self._view(record), users))
        return changes

    def _require_room_capacity(self, owner_user_id: str) -> None:
        active = 0
        for conference_id in list(self._state.conference_rooms):
            record = self._state.conferences.get(conference_id)
            if (record is not None and record.owner_user_id == owner_user_id
                    and self._room(record).members):
                active += 1
        if active >= MAX_ACTIVE_CONFERENCES_PER_OWNER:
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE, "End an existing conference first.")

    def _deadline_ms(self) -> int:
        return int(self._membership_clock() * 1000) + MEMBERSHIP_TTL_MS

    def member_session_active(self, conference_id: str, user_id: str, session_id: str) -> bool:
        record = self._state.conferences.get(conference_id)
        if record is None or record.ended:
            return False
        member = self._room(record).members.get(user_id)
        return member is not None and member.session_id == session_id

    def membership(self, user_id: str, session_id: str, conference_id: str) -> dict:
        self._session(user_id, session_id)
        if not isinstance(conference_id, str) or not conference_id or len(conference_id) > 128:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return {
            "conference_id": conference_id,
            "member_here": self.member_session_active(conference_id, user_id, session_id),
        }

    def state_for_session(self, payload: dict, user_id: str, session_id: str) -> dict:
        return {
            **payload,
            "member_here": self.member_session_active(payload["conference_id"], user_id, session_id),
        }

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
            "media_available": bool(self._relay_endpoint) and not record.ended,
            "pending_invited_user_ids": self.invitations.pending_users(record.conference_id),
            "media_state_supported": True,
            "participants": [
                {"user_id": member.user_id, "device_id": member.device_id,
                 "joined_at_ms": member.joined_at_ms,
                 "media_state_known": member.media_sequence > 0,
                 "media_sequence": member.media_sequence,
                 "muted": member.muted, "camera_enabled": member.camera_enabled}
                for member in sorted(room.members.values(), key=lambda member: member.user_id)
            ],
        }

    def _now_ms(self) -> int:
        return int(self._clock() * 1000)

    @staticmethod
    def _hash_token(token: str) -> str:
        return hashlib.sha256(token.encode("utf-8")).hexdigest()


def conference_media_grant(state: InMemoryState, route_id: str, side: str,
                           *, now_ms: int | None = None) -> tuple[str, str] | None:
    """Called under calls_lock for every registration and forwarded datagram."""
    route = state.conference_media_routes.get(route_id)
    if route is None or side not in ("a", "b"):
        return None
    record = state.conferences.get(route.conference_id)
    room = state.conference_rooms.get(route.conference_id)
    if record is None or record.ended or room is None:
        return None
    if now_ms is None:
        now_ms = int(time.monotonic() * 1000)
    for member in (route.first, route.second):
        session = state.sessions.get(member.session_id)
        if (room.members.get(member.user_id) != member or session is None
                or session.user_id != member.user_id or session.device_id != member.device_id
                or room.member_deadlines_ms.get(member.user_id, 0) <= now_ms):
            return None
    if side == "a":
        return f"call-media-{route_id}-b", route.first_registration
    return f"call-media-{route_id}-a", route.second_registration
