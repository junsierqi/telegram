"""Durable incoming-call eligibility of the current login authorization."""
from __future__ import annotations

from ..protocol import ErrorCode, ServiceError, SessionCallSettingsPayload
from ..state import InMemoryState, SessionRecord


class SessionCallSettingsService:
    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    def _session(self, session_id: str, user_id: str) -> SessionRecord:
        session = self._state.sessions.get(session_id)
        if session is None or session.user_id != user_id:
            raise ServiceError(ErrorCode.INVALID_SESSION)
        return session

    def get(self, session_id: str, user_id: str) -> SessionCallSettingsPayload:
        with self._state.persistence_guard():
            return SessionCallSettingsPayload(self._session(session_id, user_id).calls_disabled)

    def update(self, session_id: str, user_id: str, calls_disabled: bool) -> SessionCallSettingsPayload:
        if type(calls_disabled) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.persistence_guard():
            session = self._session(session_id, user_id)
            previous = session.calls_disabled
            if previous == calls_disabled:
                return SessionCallSettingsPayload(previous)
            session.calls_disabled = calls_disabled
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001 - roll back every persistence adapter failure.
                session.calls_disabled = previous
                raise ServiceError(
                    ErrorCode.UNKNOWN, "Could not save call authorization settings. Please try again."
                ) from None
            return SessionCallSettingsPayload(calls_disabled)
