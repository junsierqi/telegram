"""Voice / video call session service (M109).

State machine:

    (none) --invite--> ringing
    ringing --accept--> accepted
    ringing --decline--> declined (terminal)
    ringing --end (by caller) --> canceled (terminal)
    ringing --timeout--> missed (terminal)
    accepted --end (by either) --> ended (terminal)

The same per-session AES-256-GCM relay key (M106) seals the call's media
plane: `accept` mints the key (lazy, on first accept) so both peers see
the same value when they call `rendezvous`.

Call records are in-memory only — runtime restart drops in-flight calls,
which is acceptable for a real-time channel.
"""
from __future__ import annotations

import time
from dataclasses import replace
from typing import Callable
from secrets import token_urlsafe
from uuid import uuid4

from ..media_crypto import generate_key_b64
from ..protocol import (
    CallHistoryEntryPayload,
    CallHistoryResponsePayload,
    CallRendezvousInfoPayload,
    CallStatePayload,
    ErrorCode,
    ServiceError,
)
from ..state import CallHistoryRecord, CallRecord, InMemoryState
from .people_privacy import PeoplePrivacy


_RINGING = "ringing"
_ACCEPTED = "accepted"
_DECLINED = "declined"
_ENDED = "ended"
_CANCELED = "canceled"
_MISSED = "missed"
_TERMINAL = frozenset({_DECLINED, _ENDED, _CANCELED, _MISSED})
_ACTIVE = frozenset({_RINGING, _ACCEPTED})

_SUPPORTED_KINDS = frozenset({"audio", "video"})
CALL_MEMBERSHIP_TTL_MS = 45_000


def _resolve_user_id_for_device(state: InMemoryState, device_id: str) -> str:
    """Return the owning user_id for a device, or "" if unknown."""
    record = state.devices.get(device_id) if hasattr(state, "devices") else None
    if record is not None:
        return record.user_id
    # Fallback: walk sessions table (covers older state shapes used in tests).
    for session in state.sessions.values():
        if session.device_id == device_id:
            return session.user_id
    return ""


def _call_sessions_authenticated(state: InMemoryState, record: CallRecord) -> bool:
    participants = [(record.caller_user_id, record.caller_device_id, record.caller_session_id)]
    if record.state == _ACCEPTED:
        participants.append((record.callee_user_id, record.callee_device_id, record.callee_session_id))
    for user_id, device_id, session_id in participants:
        session = state.sessions.get(session_id)
        if session is None or session.user_id != user_id or session.device_id != device_id:
            return False
    return True


def call_sessions_active(state: InMemoryState, record: CallRecord, *, now_ms: int | None = None) -> bool:
    if not _call_sessions_authenticated(state, record):
        return False
    now_ms = int(time.monotonic() * 1000) if now_ms is None else now_ms
    if record.caller_lease_enabled and record.caller_deadline_ms <= now_ms:
        return False
    return not (record.state == _ACCEPTED and record.callee_lease_enabled
                and record.callee_deadline_ms <= now_ms)


class CallSessionService:
    def __init__(self, state: InMemoryState, *, default_relay: str = "",
                 clock: Callable[[], float] = time.time, ring_timeout_ms: int = 45_000,
                 membership_clock: Callable[[], float] = time.monotonic) -> None:
        self._state = state
        self.signaling_lock = state.calls_lock
        self._default_relay = default_relay
        self._clock = clock
        self._ring_timeout_ms = ring_timeout_ms
        self._membership_clock = membership_clock
        self.privacy = PeoplePrivacy(state, "call_privacy", ErrorCode.CALL_PRIVACY_CONFLICT, "call privacy")

    def describe(self) -> str:
        return "voice/video call session service (M109)"

    # ---- public API ----

    def create_invite(
        self,
        *,
        caller_user_id: str,
        caller_device_id: str,
        callee_user_id: str,
        callee_device_id: str,
        kind: str,
        caller_session_id: str = "",
        lease_supported: bool = False,
    ) -> CallStatePayload:
        if type(lease_supported) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not isinstance(kind, str) or kind not in _SUPPORTED_KINDS:
            raise ServiceError(ErrorCode.CALL_INVALID_KIND)
        if not isinstance(callee_user_id, str) or not isinstance(callee_device_id, str):
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        device_owner = _resolve_user_id_for_device(self._state, callee_device_id) if callee_device_id else ""
        if not callee_user_id:
            callee_user_id = device_owner
        if callee_user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        if callee_user_id == caller_user_id or (callee_device_id and device_owner != callee_user_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if any(entry.target_user_id == caller_user_id for entry in self._state.blocked_users.get(callee_user_id, ())):
            raise ServiceError(ErrorCode.BLOCKED_BY_RECIPIENT)
        if not self.privacy.shares(callee_user_id, caller_user_id):
            raise ServiceError(ErrorCode.CALLS_RESTRICTED)
        call_id = f"call_{uuid4().hex}"
        record = CallRecord(
            call_id=call_id,
            caller_user_id=caller_user_id,
            caller_device_id=caller_device_id,
            callee_user_id=callee_user_id,
            callee_device_id=callee_device_id,
            kind=kind,
            state=_RINGING,
            ring_all_devices=not callee_device_id,
            started_at_ms=self._now_ms(),
            relay_endpoint=self._default_relay,
            relay_region="dev",
            caller_session_id=self._require_session(caller_user_id, caller_device_id, caller_session_id),
            caller_lease_enabled=lease_supported,
            caller_deadline_ms=self._membership_now_ms() + CALL_MEMBERSHIP_TTL_MS if lease_supported else 0,
        )
        self._state.calls[call_id] = record
        return self._to_state_payload(record, detail="ringing")

    def accept(self, call_id: str, actor_user_id: str, device_id: str,
               *, session_id: str = "", lease_supported: bool = False) -> CallStatePayload:
        if type(lease_supported) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        record = self._lookup(call_id)
        if actor_user_id != record.callee_user_id or (record.callee_device_id and record.callee_device_id != device_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if (record.state != _RINGING or self._ring_expired(record, self._now_ms())
                or not self._active(record)):
            raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        accepted_session_id = self._require_session(actor_user_id, device_id, session_id)
        accepted_key = record.relay_key_b64 or generate_key_b64()
        accepted_at_ms = max(record.started_at_ms, self._now_ms())
        record.state = _ACCEPTED
        record.callee_session_id = accepted_session_id
        record.relay_key_b64 = accepted_key
        record.callee_device_id = device_id
        record.accepted_at_ms = accepted_at_ms
        record.callee_lease_enabled = lease_supported
        record.callee_deadline_ms = self._membership_now_ms() + CALL_MEMBERSHIP_TTL_MS if lease_supported else 0
        return self._to_state_payload(record, detail="accepted")

    def heartbeat(self, call_id: str, actor_user_id: str, device_id: str,
                  *, session_id: str) -> CallStatePayload:
        record = self._lookup(call_id)
        self._require_session(actor_user_id, device_id, session_id)
        if not self._matches_device(record, actor_user_id, device_id, session_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state not in _ACTIVE or not self._active(record):
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE)
        if actor_user_id == record.caller_user_id:
            record.caller_lease_enabled = True
            record.caller_deadline_ms = self._membership_now_ms() + CALL_MEMBERSHIP_TTL_MS
        elif record.state == _ACCEPTED:
            record.callee_lease_enabled = True
            record.callee_deadline_ms = self._membership_now_ms() + CALL_MEMBERSHIP_TTL_MS
        return self._to_state_payload(record, detail="heartbeat")

    def _membership_now_ms(self) -> int:
        return int(self._membership_clock() * 1000)

    def _active(self, record: CallRecord) -> bool:
        return call_sessions_active(self._state, record, now_ms=self._membership_now_ms())

    def decline(self, call_id: str, actor_user_id: str, device_id: str,
                *, session_id: str = "", reason: str = "declined") -> CallStatePayload:
        record = self._lookup(call_id)
        if actor_user_id != record.callee_user_id or (record.callee_device_id and record.callee_device_id != device_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if reason not in ("declined", "busy"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if (record.state != _RINGING or self._ring_expired(record, self._now_ms())
                or not self._active(record)):
            raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        self._finish(record, _DECLINED)
        return self._to_state_payload(record, detail=f"{reason}_by_callee")

    def end(self, call_id: str, actor_user_id: str, device_id: str,
            *, session_id: str = "") -> CallStatePayload:
        record = self._lookup(call_id)
        if not self._matches_device(record, actor_user_id, device_id, session_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state in _TERMINAL:
            raise ServiceError(ErrorCode.CALL_ALREADY_TERMINAL)
        if record.state == _RINGING:
            # Caller hung up while it was still ringing -> caller-side cancel.
            if actor_user_id != record.caller_user_id:
                raise ServiceError(ErrorCode.CALL_NOT_ACTIVE)
            if self._ring_expired(record, self._now_ms()):
                raise ServiceError(ErrorCode.CALL_NOT_RINGING)
            self._finish(record, _CANCELED)
            detail = "canceled_by_caller"
        else:
            self._finish(record, _ENDED)
            role = "caller" if actor_user_id == record.caller_user_id else "callee"
            detail = f"ended_by_{role}"
        return self._to_state_payload(record, detail=detail)

    def rendezvous(self, call_id: str, actor_user_id: str, device_id: str,
                   *, session_id: str = "") -> CallRendezvousInfoPayload:
        record = self._lookup(call_id)
        if not self._matches_device(record, actor_user_id, device_id, session_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state != _ACCEPTED or not self._active(record):
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE)
        if not record.relay_endpoint:
            raise ServiceError(ErrorCode.CALL_MEDIA_UNAVAILABLE)
        sender_is_caller = actor_user_id == record.caller_user_id
        own_side, peer_side = ("a", "b") if sender_is_caller else ("b", "a")
        registration = token_urlsafe(24)
        if sender_is_caller:
            record.caller_media_registration = registration
        else:
            record.callee_media_registration = registration
        return CallRendezvousInfoPayload(
            call_id=call_id,
            state=record.state,
            relay_region=record.relay_region,
            relay_endpoint=record.relay_endpoint,
            relay_key_b64=record.relay_key_b64,
            relay_sender_id=f"call-media-{call_id}-{own_side}",
            relay_recipient_id=f"call-media-{call_id}-{peer_side}",
            relay_registration=registration,
        )

    def list_history(self, user_id: str, before: str, limit: int) -> CallHistoryResponsePayload:
        if (not isinstance(before, str) or len(before) > 72
                or type(limit) is not int or not 1 <= limit <= 100):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose a valid call history page.")
        cursor = None
        if before:
            time_text, separator, call_id = before.partition(":")
            if not separator or not time_text.isascii() or not time_text.isdecimal() or not call_id:
                raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose a valid call history page.")
            cursor = (int(time_text), call_id)
        records = sorted(
            (record for record in self._state.call_history.values()
             if self._history_visible(record, user_id)
             and (cursor is None or (record.ended_at_ms, record.call_id) < cursor)),
            key=lambda record: (record.ended_at_ms, record.call_id), reverse=True,
        )
        page = records[:limit]
        next_before = f"{page[-1].ended_at_ms}:{page[-1].call_id}" if len(records) > limit else ""
        return CallHistoryResponsePayload([self._history_entry(record, user_id) for record in page], next_before)

    def expire_ringing(self) -> list[CallStatePayload]:
        now = self._now_ms()
        expired = []
        for record in list(self._state.calls.values()):
            if record.state in _TERMINAL and now - record.finished_at_ms >= 300_000:
                self._state.calls.pop(record.call_id, None)
            elif record.state in _ACTIVE and not self._active(record):
                detail = ("participant_session_ended" if not _call_sessions_authenticated(self._state, record)
                          else "participant_membership_expired")
                try:
                    self._finish(record, _ENDED if record.state == _ACCEPTED else _CANCELED)
                except ServiceError:
                    continue
                expired.append(self._to_state_payload(record, detail=detail))
            elif record.state == _RINGING and self._ring_expired(record, now):
                try:
                    self._finish(record, _MISSED)
                except ServiceError:
                    # Keep the call pending until its result can be saved. The
                    # periodic sweep will retry without sending a false event.
                    continue
                expired.append(self._to_state_payload(record, detail="ring_timeout"))
        return expired

    def delete_history(self, user_id: str, call_id: str, delete_all: bool,
                       for_everyone: bool) -> dict[str, list[str]]:
        if (not isinstance(call_id, str) or type(delete_all) is not bool or type(for_everyone) is not bool
                or bool(call_id) == delete_all):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose which calls to delete.")
        if delete_all:
            records = [record for record in self._state.call_history.values() if self._history_visible(record, user_id)]
        else:
            record = self._state.call_history.get(call_id)
            if record is None or not self._history_visible(record, user_id):
                raise ServiceError(ErrorCode.UNKNOWN_CALL)
            records = [record]
        changes: dict[str, list[str]] = {user_id: []}
        for record in records:
            participants = [record.caller_user_id, record.callee_user_id]
            for participant in participants if for_everyone else [user_id]:
                if participant not in record.hidden_for_user_ids:
                    changes.setdefault(participant, []).append(record.call_id)
            hidden = list(dict.fromkeys(record.hidden_for_user_ids + (participants if for_everyone else [user_id])))
            if len(hidden) == len(participants):
                self._state.call_history.pop(record.call_id, None)
            else:
                self._state.call_history[record.call_id] = replace(record, hidden_for_user_ids=hidden)
        if records:
            try:
                self._state.save_runtime_state()
            except Exception:
                for record in records:
                    self._state.call_history[record.call_id] = record
                raise ServiceError(ErrorCode.UNKNOWN, "Could not delete call history. Try again.") from None
        return changes

    def _finish(self, record: CallRecord, outcome: str) -> None:
        history = CallHistoryRecord(
            call_id=record.call_id, caller_user_id=record.caller_user_id, callee_user_id=record.callee_user_id,
            kind=record.kind, outcome=outcome, started_at_ms=record.started_at_ms,
            accepted_at_ms=record.accepted_at_ms,
            ended_at_ms=max(record.started_at_ms, record.accepted_at_ms, self._now_ms()),
        )
        self._state.call_history[record.call_id] = history
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.call_history.pop(record.call_id, None)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not save the call result. Try again.") from None
        record.state = outcome
        record.finished_at_ms = history.ended_at_ms
        record.relay_key_b64 = ""

    def _now_ms(self) -> int:
        return int(self._clock() * 1000)

    def _ring_expired(self, record: CallRecord, now_ms: int) -> bool:
        return now_ms - record.started_at_ms >= self._ring_timeout_ms

    @staticmethod
    def _history_visible(record: CallHistoryRecord, user_id: str) -> bool:
        return user_id in (record.caller_user_id, record.callee_user_id) and user_id not in record.hidden_for_user_ids

    def _history_entry(self, record: CallHistoryRecord, user_id: str) -> CallHistoryEntryPayload:
        outgoing = record.caller_user_id == user_id
        peer = record.callee_user_id if outgoing else record.caller_user_id
        profile = self._state.users.get(peer)
        return CallHistoryEntryPayload(
            call_id=record.call_id, peer_user_id=peer,
            peer_display_name=profile.public_display_name if profile else "Deleted Account",
            outgoing=outgoing, kind=record.kind, outcome=record.outcome,
            started_at_ms=record.started_at_ms, ended_at_ms=record.ended_at_ms,
            duration_ms=record.ended_at_ms - record.accepted_at_ms if record.outcome == _ENDED else 0,
        )

    # ---- signaling internals ----

    def notification_devices(self, call_id: str) -> dict[str, str]:
        record = self._lookup(call_id)
        return {
            record.caller_user_id: record.caller_device_id,
            record.callee_user_id: "" if record.ring_all_devices else record.callee_device_id,
        }

    @staticmethod
    def _matches_device(record: CallRecord, user_id: str, device_id: str, session_id: str = "") -> bool:
        if user_id == record.caller_user_id:
            return record.caller_device_id == device_id and (not session_id or record.caller_session_id == session_id)
        return (user_id == record.callee_user_id
                and (not record.callee_device_id or record.callee_device_id == device_id)
                and (not session_id or not record.callee_session_id or record.callee_session_id == session_id))

    def _require_session(self, user_id: str, device_id: str, session_id: str) -> str:
        if not session_id:
            session_id = next((key for key, session in self._state.sessions.items()
                               if session.user_id == user_id and session.device_id == device_id), "")
        session = self._state.sessions.get(session_id)
        if session is None or session.user_id != user_id or session.device_id != device_id:
            raise ServiceError(ErrorCode.INVALID_SESSION)
        return session_id

    def _lookup(self, call_id: str) -> CallRecord:
        record = self._state.calls.get(call_id)
        if record is None:
            raise ServiceError(ErrorCode.UNKNOWN_CALL)
        return record

    @staticmethod
    def _to_state_payload(record: CallRecord, *, detail: str) -> CallStatePayload:
        return CallStatePayload(
            call_id=record.call_id,
            caller_user_id=record.caller_user_id,
            caller_device_id=record.caller_device_id,
            callee_user_id=record.callee_user_id,
            callee_device_id=record.callee_device_id,
            kind=record.kind,
            state=record.state,
            detail=detail,
            lease_timeout_ms=CALL_MEMBERSHIP_TTL_MS
            if record.caller_lease_enabled or record.callee_lease_enabled else 0,
        )
