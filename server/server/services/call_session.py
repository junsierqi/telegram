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
from contextlib import AbstractContextManager, nullcontext
from dataclasses import replace
from typing import Callable
from secrets import token_urlsafe
from uuid import uuid4

from ..media_crypto import generate_key_b64
from ..protocol import (
    CallHistoryEntryPayload,
    MessageDeliverPayload,
    CallHistoryResponsePayload,
    CallRendezvousInfoPayload,
    CallStatePayload,
    PendingCallsPayload,
    ErrorCode,
    ServiceError,
)
from ..state import CallHistoryRecord, CallRecord, InMemoryState
from .call_history_receipts import CallHistoryReceipts
from .call_messages import CallHistoryMessages, CallMessageIndex, call_history_message_visible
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
MAX_PENDING_CALLS = 32


def _valid_history_identifier(value: object) -> bool:
    if not isinstance(value, str) or not value:
        return False
    try:
        return len(value.encode("utf-8")) <= 128
    except UnicodeError:
        return False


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
                 membership_clock: Callable[[], float] = time.monotonic,
                 history_messages: CallHistoryMessages | None = None,
                 on_history_message: Callable[[MessageDeliverPayload], None] | None = None) -> None:
        self._state = state
        self._history_receipts = CallHistoryReceipts(state)
        self._history_messages = history_messages
        self._on_history_message = on_history_message
        self.signaling_lock = state.calls_lock
        self._default_relay = default_relay
        self._clock = clock
        self._ring_timeout_ms = ring_timeout_ms
        self._membership_clock = membership_clock
        self._pending_by_user: dict[str, set[str]] = {}
        self._requests: dict[tuple[str, str], tuple[str, tuple[str, str, str, bool]]] = {}
        for record in state.calls.values():
            if record.state == _RINGING:
                self._pending_by_user.setdefault(record.callee_user_id, set()).add(record.call_id)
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
        request_id: str = "",
    ) -> CallStatePayload:
        if type(lease_supported) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        self._validate_request_id(request_id)
        caller_session_id = self._require_session(caller_user_id, caller_device_id, caller_session_id)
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
        request_key = (caller_session_id, request_id)
        fingerprint = (callee_user_id, callee_device_id, kind, lease_supported)
        existing = self._requests.get(request_key) if request_id else None
        if existing is not None:
            existing_id, previous = existing
            record = self._state.calls.get(existing_id)
            if record is not None:
                if previous != fingerprint:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Use a new request id for a different call.")
                result = self.get(record.call_id, caller_user_id, caller_device_id, session_id=caller_session_id)
                result.detail = "request_replayed"
                return result
            self._requests.pop(request_key, None)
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
            request_id=request_id,
        )
        self._state.calls[call_id] = record
        self._pending_by_user.setdefault(record.callee_user_id, set()).add(record.call_id)
        if request_id:
            self._requests[request_key] = (record.call_id, fingerprint)
        return self._to_state_payload(record, detail="ringing", session_id=record.caller_session_id)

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
        if self._state.sessions[accepted_session_id].calls_disabled:
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        accepted_key = record.relay_key_b64 or generate_key_b64()
        accepted_at_ms = max(record.started_at_ms, self._now_ms())
        record.state = _ACCEPTED
        record.callee_session_id = accepted_session_id
        record.relay_key_b64 = accepted_key
        record.callee_device_id = device_id
        record.accepted_at_ms = accepted_at_ms
        record.callee_lease_enabled = lease_supported
        record.callee_deadline_ms = self._membership_now_ms() + CALL_MEMBERSHIP_TTL_MS if lease_supported else 0
        self._remove_pending(record)
        return self._to_state_payload(record, detail="accepted", session_id=accepted_session_id)

    def heartbeat(self, call_id: str, actor_user_id: str, device_id: str,
                  *, session_id: str) -> CallStatePayload:
        record = self._lookup(call_id)
        self._require_exact_session(actor_user_id, device_id, session_id)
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
        return self._to_state_payload(record, detail="heartbeat", session_id=session_id)

    def get(self, call_id: str, actor_user_id: str, device_id: str,
            *, session_id: str) -> CallStatePayload:
        self._require_exact_session(actor_user_id, device_id, session_id)
        record = self._lookup(call_id)
        if actor_user_id not in (record.caller_user_id, record.callee_user_id):
            raise ServiceError(ErrorCode.CALL_PARTICIPANT_DENIED)
        if record.state in _ACTIVE and (not self._active(record)
                or (record.state == _RINGING and self._ring_expired(record, self._now_ms()))):
            raise ServiceError(ErrorCode.CALL_NOT_ACTIVE)
        return self._to_state_payload(record, detail=record.state, session_id=session_id)

    def pending(self, actor_user_id: str, device_id: str, *, session_id: str) -> PendingCallsPayload:
        self._require_exact_session(actor_user_id, device_id, session_id)
        if self._state.sessions[session_id].calls_disabled:
            return PendingCallsPayload([], False)
        records = []
        ids = self._pending_by_user.get(actor_user_id, set())
        for call_id in list(ids):
            record = self._state.calls.get(call_id)
            if record is None or record.state != _RINGING or record.callee_user_id != actor_user_id:
                ids.discard(call_id)
                continue
            if (record.callee_device_id and record.callee_device_id != device_id
                    or not self._active(record) or self._ring_expired(record, self._now_ms())):
                continue
            records.append(record)
        if not ids:
            self._pending_by_user.pop(actor_user_id, None)
        records.sort(key=lambda record: (record.started_at_ms, record.call_id))
        return PendingCallsPayload([
            self._to_state_payload(record, detail="ringing", session_id=session_id)
            for record in records[:MAX_PENDING_CALLS]
        ], len(records) > MAX_PENDING_CALLS)

    def owned_here(self, call_id: str, session_id: str) -> bool:
        record = self._state.calls.get(call_id)
        return bool(record and session_id and session_id in (record.caller_session_id, record.callee_session_id))

    def request_id_for_session(self, call_id: str, session_id: str) -> str:
        record = self._state.calls.get(call_id)
        return record.request_id if record and record.caller_session_id == session_id else ""

    @staticmethod
    def _validate_request_id(request_id: str) -> None:
        if (not isinstance(request_id, str) or len(request_id) > 128
                or any(not (character.isascii() and (character.isalnum() or character in "_-"))
                       for character in request_id)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)

    def get_request(self, request_id: str, actor_user_id: str, device_id: str,
                    *, session_id: str) -> CallStatePayload:
        self._require_exact_session(actor_user_id, device_id, session_id)
        self._validate_request_id(request_id)
        existing = self._requests.get((session_id, request_id)) if request_id else None
        if existing is None:
            raise ServiceError(ErrorCode.UNKNOWN_CALL)
        return self.get(existing[0], actor_user_id, device_id, session_id=session_id)

    def _remove_pending(self, record: CallRecord) -> None:
        ids = self._pending_by_user.get(record.callee_user_id)
        if ids is not None:
            ids.discard(record.call_id)
            if not ids:
                self._pending_by_user.pop(record.callee_user_id, None)

    def _require_exact_session(self, user_id: str, device_id: str, session_id: str) -> str:
        if not isinstance(session_id, str) or not session_id:
            raise ServiceError(ErrorCode.INVALID_SESSION)
        return self._require_session(user_id, device_id, session_id)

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
        return self._to_state_payload(record, detail=f"{reason}_by_callee", session_id=session_id)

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
        return self._to_state_payload(record, detail=detail, session_id=session_id)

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

    def _history_mutation(self) -> AbstractContextManager[None]:
        return (self._history_messages.call_history_mutation()
                if self._history_messages is not None else nullcontext())

    def list_history(self, user_id: str, before: str, limit: int) -> CallHistoryResponsePayload:
        with self.signaling_lock, self._history_mutation(), self._state.persistence_guard():
            return self._list_history(user_id, before, limit)

    def _list_history(self, user_id: str, before: str, limit: int) -> CallHistoryResponsePayload:
        if (not isinstance(before, str) or len(before) > 72
                or type(limit) is not int or not 1 <= limit <= 100):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose a valid call history page.")
        cursor = None
        if before:
            time_text, separator, call_id = before.partition(":")
            if not separator or not time_text.isascii() or not time_text.isdecimal() or not call_id:
                raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose a valid call history page.")
            cursor = (int(time_text), call_id)
        message_index: CallMessageIndex = {}
        records = sorted(
            (record for record in self._state.call_history.values()
             if self._history_visible(record, user_id, message_index)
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
        for user_id, ids in list(self._pending_by_user.items()):
            ids.intersection_update(self._state.calls)
            if not ids:
                self._pending_by_user.pop(user_id, None)
        for key, (call_id, _) in list(self._requests.items()):
            if call_id not in self._state.calls or key[0] not in self._state.sessions:
                self._requests.pop(key, None)
        return expired

    def delete_history(self, user_id: str, call_id: str, delete_all: bool,
                       for_everyone: bool) -> dict[str, list[str]]:
        with self.signaling_lock, self._history_mutation(), self._state.account_settings_lock:
            return self._delete_history_selection(user_id, call_id, delete_all, for_everyone)

    def delete_history_batch(self, user_id: str, call_ids: list[str],
                             for_everyone: bool, *, request_id: str = "") -> dict[str, list[str]]:
        with self.signaling_lock, self._history_mutation(), self._state.account_settings_lock:
            return self._delete_history_selection(user_id, "", False, for_everyone, call_ids, request_id)

    def _delete_history_selection(self, user_id: str, call_id: str, delete_all: bool,
                                  for_everyone: bool,
                                  call_ids: list[str] | None = None,
                                  request_id: str = "") -> dict[str, list[str]]:
        self._validate_request_id(request_id)
        selected = [] if call_ids is None else call_ids
        if (not isinstance(call_id, str) or type(delete_all) is not bool or type(for_everyone) is not bool
                or not isinstance(selected, list) or len(selected) > 10_000
                or any(not _valid_history_identifier(value) for value in selected)
                or len(set(selected)) != len(selected)
                or sum((bool(call_id), delete_all, bool(selected))) != 1):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose which calls to delete.")
        fingerprint = ""
        if request_id:
            if not selected:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a batch for this request id.")
            fingerprint = self._history_receipts.fingerprint(selected, for_everyone)
            if self._history_receipts.replayed(user_id, request_id, fingerprint, self._now_ms()):
                return {user_id: list(selected)}
        message_index: CallMessageIndex = {}
        if delete_all:
            records = [record for record in self._state.call_history.values() if self._history_visible(record, user_id, message_index)]
        else:
            records = []
            # Authorize the whole selection before changing any record.
            for identifier in selected or [call_id]:
                record = self._state.call_history.get(identifier)
                if record is None or not self._history_visible(record, user_id, message_index):
                    raise ServiceError(ErrorCode.UNKNOWN_CALL)
                records.append(record)
        receipt = (self._history_receipts.prepare(user_id, request_id, fingerprint, self._now_ms())
                   if request_id else None)
        message_changes = (self._history_messages.delete_call_messages(records, user_id, for_everyone)
                           if self._history_messages is not None else nullcontext())
        with self._state.persistence_guard(), message_changes:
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
                if receipt:
                    self._history_receipts.apply(user_id, receipt)
                try:
                    self._state.save_runtime_state()
                except Exception:
                    for record in records:
                        self._state.call_history[record.call_id] = record
                    if receipt:
                        self._history_receipts.rollback(user_id, receipt)
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not delete call history. Try again.") from None
            return changes

    def _finish(self, record: CallRecord, outcome: str) -> None:
        history = CallHistoryRecord(
            call_id=record.call_id, caller_user_id=record.caller_user_id, callee_user_id=record.callee_user_id,
            kind=record.kind, outcome=outcome, started_at_ms=record.started_at_ms,
            accepted_at_ms=record.accepted_at_ms,
            ended_at_ms=max(record.started_at_ms, record.accepted_at_ms, self._now_ms()),
        )
        delivery = None
        if self._history_messages is not None:
            history, delivery = self._history_messages.record_call_result(history)
        else:
            with self._state.persistence_guard():
                self._state.call_history[record.call_id] = history
                try:
                    self._state.save_runtime_state()
                except Exception:
                    self._state.call_history.pop(record.call_id, None)
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the call result. Try again.") from None
        record.state = outcome
        record.finished_at_ms = history.ended_at_ms
        record.relay_key_b64 = ""
        self._remove_pending(record)
        if delivery is not None and self._on_history_message is not None:
            self._on_history_message(delivery)

    def _now_ms(self) -> int:
        return int(self._clock() * 1000)

    def _ring_expired(self, record: CallRecord, now_ms: int) -> bool:
        return now_ms - record.started_at_ms >= self._ring_timeout_ms

    def _history_visible(
        self, record: CallHistoryRecord, user_id: str,
        message_index: CallMessageIndex | None = None,
    ) -> bool:
        return (user_id in (record.caller_user_id, record.callee_user_id)
                and user_id not in record.hidden_for_user_ids
                and call_history_message_visible(self._state, record, user_id, message_index))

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
            conversation_id=record.conversation_id, message_id=record.message_id,
            message_version=record.message_version,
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
        record = self._state.calls.get(call_id) if isinstance(call_id, str) else None
        if record is None:
            raise ServiceError(ErrorCode.UNKNOWN_CALL)
        return record

    def _to_state_payload(self, record: CallRecord, *, detail: str, session_id: str = "") -> CallStatePayload:
        caller = self._state.users.get(record.caller_user_id)
        callee = self._state.users.get(record.callee_user_id)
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
            owned_here=self.owned_here(record.call_id, session_id),
            caller_display_name=caller.public_display_name if caller else "",
            callee_display_name=callee.public_display_name if callee else "",
            request_id=self.request_id_for_session(record.call_id, session_id),
        )
