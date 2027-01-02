"""Owner-private, durable preference for the current Quick Reaction choices."""
from __future__ import annotations

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


class FavoriteReactionSettingsService:
    _KEY = "favorite_reaction_settings"
    _CHOICES = frozenset(("+1", "heart", "fire", "laugh", "sad"))
    _MAX_REVISION = 2_147_483_647

    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    def _require_user(self, user_id: str) -> None:
        if user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)

    def _snapshot(self, user_id: str) -> dict:
        settings = self._state.account_settings.get(user_id, {})
        if self._KEY not in settings:
            return {"revision": 0, "emoji": None}
        stored = settings[self._KEY]
        if not isinstance(stored, dict):
            raise ServiceError(ErrorCode.UNKNOWN, "Favorite reaction preferences are unavailable.")
        revision, emoji = stored.get("revision"), stored.get("emoji")
        if (type(revision) is not int or not 0 <= revision <= self._MAX_REVISION
                or (revision == 0 and emoji is not None)
                or (revision > 0 and (not isinstance(emoji, str) or emoji not in self._CHOICES))):
            raise ServiceError(ErrorCode.UNKNOWN, "Favorite reaction preferences are unavailable.")
        return {"revision": revision, "emoji": emoji}

    def get(self, user_id: str) -> dict:
        with self._state.account_settings_lock, self._state.persistence_guard():
            self._require_user(user_id)
            return self._snapshot(user_id)

    def update(self, user_id: str, revision: int, emoji: str) -> tuple[dict, bool]:
        with self._state.account_settings_lock, self._state.persistence_guard():
            self._require_user(user_id)
            if (type(revision) is not int or not 0 <= revision <= self._MAX_REVISION
                    or not isinstance(emoji, str) or emoji not in self._CHOICES):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            current = self._snapshot(user_id)
            if revision != current["revision"]:
                raise ServiceError(ErrorCode.FAVORITE_REACTION_SETTINGS_CONFLICT)
            if emoji == current["emoji"]:
                return current, False
            if revision == self._MAX_REVISION:
                raise ServiceError(ErrorCode.FAVORITE_REACTION_SETTINGS_CONFLICT)
            previous = self._state.account_settings.get(user_id)
            stored = (previous or {}).get(self._KEY, {})
            proposed = {"revision": revision + 1, "emoji": emoji}
            self._state.account_settings[user_id] = {
                **(previous or {}), self._KEY: {**stored, **proposed},
            }
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001
                # Every snapshot backend must restore the record before reporting its failure.
                if previous is None:
                    self._state.account_settings.pop(user_id, None)
                else:
                    self._state.account_settings[user_id] = previous
                raise ServiceError(
                    ErrorCode.UNKNOWN, "Could not save your favorite reaction. Please try again.",
                ) from None
            return proposed, True
