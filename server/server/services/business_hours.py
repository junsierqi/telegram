from __future__ import annotations

from datetime import datetime, timezone
from functools import lru_cache
from zoneinfo import ZoneInfo, available_timezones

from ..protocol import BusinessHoursUpdateRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState

WEEK_MINUTES = 7 * 24 * 60


@lru_cache(maxsize=1)
def _timezones() -> dict:
    return {
        "UTC": timezone.utc,
        **{name: ZoneInfo(name) for name in sorted(available_timezones()) if "/" in name},
    }


class BusinessHoursService:
    def __init__(self, state: InMemoryState):
        self._state = state
        # Complete cold zone-file I/O before the application can accept RPCs.
        # The cached zone objects still compute offsets at each request instant.
        _timezones()

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            return {
                "enabled": False, "timezone": "", "week": [], "revision": 0,
                **features.get("business_hours", {}),
                "premium": bool(features.get("premium")),
            }

    def published(self, actor: str, now: float) -> dict:
        schedule = self.get(actor)
        if not schedule["enabled"] or not schedule["premium"]:
            return {"available": False}
        zone = _timezones().get(schedule["timezone"])
        if zone is None:
            return {"available": False}
        local = datetime.fromtimestamp(now, zone)
        minute = local.weekday() * 1440 + local.hour * 60 + local.minute
        return {
            "available": True,
            "timezone": schedule["timezone"],
            "week": schedule["week"],
            "open_now": any(item["start"] <= minute < item["end"] for item in schedule["week"]),
        }

    @staticmethod
    def timezones(now: float) -> dict:
        instant = datetime.fromtimestamp(now, timezone.utc)
        return {"timezones": [
            {"id": name, "name": name.replace("_", " "), "utc_offset": int(instant.astimezone(zone).utcoffset().total_seconds())}
            for name, zone in _timezones().items()
        ]}

    def update(self, actor: str, request: BusinessHoursUpdateRequestPayload) -> tuple[dict, bool]:
        if (type(request.enabled) is not bool or type(request.revision) is not int or request.revision < 0
                or not isinstance(request.timezone, str)
                or (request.timezone not in _timezones() and (request.enabled or request.timezone != ""))):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid business schedule and time zone.")
        week = self._normalize(request.week)
        values = {"enabled": request.enabled, "timezone": request.timezone, "week": week}
        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            current = self.get(actor)
            if not current["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Business Hours require Premium.")
            if current["revision"] != request.revision:
                raise ServiceError(ErrorCode.BUSINESS_HOURS_CONFLICT, "Business hours changed on another device.")
            if all(current[key] == value for key, value in values.items()):
                return current, False
            features = self._state.account_features[actor]
            self._state.account_features[actor] = {**features, "business_hours": {
                **values, "revision": request.revision + 1,
            }}
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001 - Restore staged features for any save failure.
                self._state.account_features[actor] = features
                raise ServiceError(ErrorCode.UNKNOWN, "Business hours could not be saved.") from None
            return self.get(actor), True

    @staticmethod
    def _normalize(values: object) -> list[dict]:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose valid weekly opening hours.")
        if not isinstance(values, list) or len(values) > 256:
            raise invalid
        ranges = []
        for value in values:
            if not isinstance(value, dict):
                raise invalid
            start, end = value.get("start"), value.get("end")
            if (type(start) is not int or type(end) is not int
                    or not 0 <= start < min(end, WEEK_MINUTES) or end > WEEK_MINUTES + 360):
                raise invalid
            ranges.append((start, min(end, WEEK_MINUTES)))
            if end > WEEK_MINUTES:
                ranges.append((0, end - WEEK_MINUTES))
        merged = []
        for start, end in sorted(ranges):
            if merged and start <= merged[-1]["end"]:
                merged[-1]["end"] = max(merged[-1]["end"], end)
            else:
                merged.append({"start": start, "end": end})
        return merged
