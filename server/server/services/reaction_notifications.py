"""Owned, versioned reaction and poll notification preferences."""
from __future__ import annotations

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


class ReactionNotificationSettingsService:
    _KEY = "reaction_notification_settings"
    _DEFAULTS = {"messages_from": 2, "poll_votes_from": 2, "show_previews": True}
    _MAX_REVISION = 2_147_483_647

    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    def _require_user(self, user_id: str) -> None:
        if user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)

    def _snapshot(self, user_id: str) -> dict:
        stored = self._state.account_settings.get(user_id, {}).get(self._KEY, {})
        return {"revision": stored.get("revision", 0),
                **{key: stored.get(key, value) for key, value in self._DEFAULTS.items()}}

    def get(self, user_id: str) -> dict:
        with self._state.account_settings_lock:
            self._require_user(user_id)
            return self._snapshot(user_id)

    def update(
        self, user_id: str, revision: int, *, messages_from: int | None = None,
        poll_votes_from: int | None = None, show_previews: bool | None = None,
    ) -> tuple[dict, bool]:
        if type(revision) is not int or not 0 <= revision <= self._MAX_REVISION:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        values = {"messages_from": messages_from, "poll_votes_from": poll_votes_from,
                  "show_previews": show_previews}
        if all(value is None for value in values.values()):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        for audience in (messages_from, poll_votes_from):
            if audience is not None and (type(audience) is not int or audience not in (0, 1, 2)):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if show_previews is not None and type(show_previews) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock:
            self._require_user(user_id)
            current = self._snapshot(user_id)
            if revision != current["revision"]:
                raise ServiceError(ErrorCode.REACTION_NOTIFICATION_SETTINGS_CONFLICT)
            proposed = {**current, **{key: value for key, value in values.items() if value is not None}}
            if proposed == current:
                return current, False
            if revision == self._MAX_REVISION:
                raise ServiceError(ErrorCode.REACTION_NOTIFICATION_SETTINGS_CONFLICT)
            proposed["revision"] = revision + 1
            previous = self._state.account_settings.get(user_id)
            stored = (previous or {}).get(self._KEY, {})
            account = {**(previous or {}), self._KEY: {**stored, **proposed}}
            with self._state.persistence_guard():
                self._state.account_settings[user_id] = account
                try:
                    self._state.save_runtime_state()
                except Exception:
                    if previous is None:
                        self._state.account_settings.pop(user_id, None)
                    else:
                        self._state.account_settings[user_id] = previous
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save notification preferences. Please try again.") from None
            return proposed, True
