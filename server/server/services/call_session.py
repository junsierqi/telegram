"""Voice / video call session service (M109).

State machine:

    (none) --invite--> ringing
    ringing --accept--> accepted
    ringing --decline--> declined (terminal)
    ringing --end (by caller) --> canceled (terminal)
    accepted --end (by either) --> ended (terminal)

The same per-session AES-256-GCM relay key (M106) seals the call's media
plane: `accept` mints the key (lazy, on first accept) so both peers see
the same value when they call `rendezvous`.

Call records are in-memory only — runtime restart drops in-flight calls,
which is acceptable for a real-time channel.
"""
from __future__ import annotations

from threading import RLock
from uuid import uuid4

from ..media_crypto import generate_key_b64
from ..protocol import (
    CallRendezvousInfoPayload,
    CallStatePayload,
    ErrorCode,
    ServiceError,
)
from ..state import CallRecord, InMemoryState


_RINGING = "ringing"
_ACCEPTED = "accepted"
_DECLINED = "declined"
_ENDED = "ended"
_CANCELED = "canceled"
_TERMINAL = frozenset({_DECLINED, _ENDED, _CANCELED})
_ACTIVE = frozenset({_RINGING, _ACCEPTED})

_SUPPORTED_KINDS = frozenset({"audio", "video"})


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


class CallSessionService:
    def __init__(self, state: InMemoryState, *, default_relay: str = "relay.example.internal:5000") -> None:
        self._state = state
        self.signaling_lock = RLock()
        self._default_relay = default_relay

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
    ) -> CallStatePayload:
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
            relay_endpoint=self._default_relay,
            relay_region="dev",
        )
        self._state.calls[call_id] = record
        return self._to_state_payload(record, detail="ringing")

    def accept(self, call_id: str, actor_user_id: str, device_id: str) -> CallStatePayload:
        record = self._lookup(call_id)
        if actor_user_id != record.callee_user_id or (record.callee_device_id and record.callee_device_id != device_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state != _RINGING:
            raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        record.state = _ACCEPTED
        if not record.relay_key_b64:
            record.relay_key_b64 = generate_key_b64()
        record.callee_device_id = device_id
        return self._to_state_payload(record, detail="accepted")

    def decline(self, call_id: str, actor_user_id: str, device_id: str) -> CallStatePayload:
        record = self._lookup(call_id)
        if actor_user_id != record.callee_user_id or (record.callee_device_id and record.callee_device_id != device_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state != _RINGING:
            raise ServiceError(ErrorCode.CALL_NOT_RINGING)
        record.state = _DECLINED
        return self._to_state_payload(record, detail="declined_by_callee")

    def end(self, call_id: str, actor_user_id: str, device_id: str) -> CallStatePayload:
        record = self._lookup(call_id)
        if not self._matches_device(record, actor_user_id, device_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state in _TERMINAL:
            raise ServiceError(ErrorCode.CALL_ALREADY_TERMINAL)
        if record.state == _RINGING:
            # Caller hung up while it was still ringing -> caller-side cancel.
            if actor_user_id != record.caller_user_id:
                raise ServiceError(ErrorCode.CALL_NOT_ACTIVE)
            record.state = _CANCELED
            detail = "canceled_by_caller"
        else:
            record.state = _ENDED
            role = "caller" if actor_user_id == record.caller_user_id else "callee"
            detail = f"ended_by_{role}"
        return self._to_state_payload(record, detail=detail)

    def rendezvous(self, call_id: str, actor_user_id: str, device_id: str) -> CallRendezvousInfoPayload:
        record = self._lookup(call_id)
        if not self._matches_device(record, actor_user_id, device_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state != _ACCEPTED:
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE)
        return CallRendezvousInfoPayload(
            call_id=call_id,
            state=record.state,
            relay_region=record.relay_region,
            relay_endpoint=record.relay_endpoint,
            relay_key_b64=record.relay_key_b64,
        )

    # ---- internals ----

    def notification_devices(self, call_id: str) -> dict[str, str]:
        record = self._lookup(call_id)
        return {
            record.caller_user_id: record.caller_device_id,
            record.callee_user_id: "" if record.ring_all_devices else record.callee_device_id,
        }

    @staticmethod
    def _matches_device(record: CallRecord, user_id: str, device_id: str) -> bool:
        if user_id == record.caller_user_id:
            return record.caller_device_id == device_id
        return user_id == record.callee_user_id and (not record.callee_device_id or record.callee_device_id == device_id)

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
        )
