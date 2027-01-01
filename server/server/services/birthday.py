from __future__ import annotations

from collections.abc import Callable
from datetime import date, datetime, timezone

from ..protocol import BirthdayUpdateRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState


class BirthdayService:
    def __init__(self, state: InMemoryState, clock: Callable[[], float]):
        self._state = state
        self._clock = clock

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            settings = self._state.account_settings.get(actor, {}).get("birthday", {})
            return {
                "date": settings.get("date"),
                "audience": settings.get("audience", "contacts"),
                "always": list(settings.get("always", ())),
                "never": list(settings.get("never", ())),
                "revision": settings.get("revision", 0),
            }

    def _birth_date(self, values: object) -> dict | None:
        if values == {}:
            return None
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid birthday.")
        if not isinstance(values, dict):
            raise invalid
        day, month, year = values.get("day"), values.get("month"), values.get("year", 0)
        if any(type(value) is not int for value in (day, month, year)):
            raise invalid
        today = datetime.fromtimestamp(self._clock(), timezone.utc).date()
        if year and not 1875 <= year <= today.year:
            raise invalid
        try:
            birthday = date(year or 2000, month, day)
        except ValueError:
            raise invalid from None
        if year and birthday > today:
            raise invalid
        return {"day": day, "month": month, "year": year}

    def _privacy(self, actor: str, values: object) -> dict:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose who can see your birthday.")
        if not isinstance(values, dict):
            raise invalid
        audience = values.get("audience")
        always, never = values.get("always", []), values.get("never", [])
        if (audience not in ("everybody", "contacts", "nobody")
                or any(not isinstance(group, list) or len(group) > 100
                       or any(not isinstance(user, str) or user == actor or user not in self._state.users for user in group)
                       for group in (always, never))):
            raise invalid
        if len(set(always) | set(never)) != len(always) + len(never):
            raise invalid
        return {"audience": audience, "always": sorted(always), "never": sorted(never)}

    def update(self, actor: str, request: BirthdayUpdateRequestPayload) -> tuple[dict, bool]:
        if type(request.revision) is not int or request.revision < 0 or (request.date is None and request.privacy is None):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock:
            current = self.get(actor)
            if request.revision != current["revision"]:
                raise ServiceError(ErrorCode.BIRTHDAY_CONFLICT, "The birthday settings changed on another device.")
            updated = dict(current)
            if request.date is not None:
                updated["date"] = self._birth_date(request.date)
            if request.privacy is not None:
                updated.update(self._privacy(actor, request.privacy))
            if updated == current:
                return current, False
            updated["revision"] += 1
            with self._state.persistence_guard():
                previous = self._state.account_settings.get(actor)
                self._state.account_settings[actor] = {**(previous or {}), "birthday": updated}
                try:
                    self._state.save_runtime_state()
                except Exception:  # noqa: BLE001 - Roll back staged state for any persistence failure.
                    if previous is None:
                        self._state.account_settings.pop(actor, None)
                    else:
                        self._state.account_settings[actor] = previous
                    raise ServiceError(ErrorCode.UNKNOWN, "The birthday settings could not be saved.") from None
                return updated, True


    def published(self, actor: str, viewer: str) -> dict | None:
        settings = self.get(actor)
        if actor == viewer:
            return settings["date"]
        if not settings["date"] or viewer in settings["never"]:
            return None
        if viewer in settings["always"] or settings["audience"] == "everybody":
            return settings["date"]
        if settings["audience"] == "contacts":
            with self._state.contacts_lock:
                if viewer in self._state.contacts.get(actor, ()):
                    return settings["date"]
        return None
