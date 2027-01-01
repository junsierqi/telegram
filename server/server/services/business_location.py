from __future__ import annotations

from ..protocol import BusinessLocationUpdateRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState


class BusinessLocationService:
    def __init__(self, state: InMemoryState):
        self._state = state

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            return {"address": "", "latitude_e6": None, "longitude_e6": None, "revision": 0,
                    **features.get("business_location", {}), "premium": bool(features.get("premium"))}

    def published(self, actor: str) -> dict:
        location = self.get(actor)
        if not location["premium"] or not location["address"]:
            return {}
        return {key: location[key] for key in ("address", "latitude_e6", "longitude_e6")}

    def update(self, actor: str, payload: BusinessLocationUpdateRequestPayload) -> tuple[dict, bool]:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a valid address and optional map coordinates.")
        if (type(payload.revision) is not int or payload.revision < 0
                or not isinstance(payload.address, str) or len(payload.address) > 512):
            raise invalid
        address = payload.address.strip().replace("\r\n", "\n")
        if (any((ord(char) < 32 and char != "\n") or 0xD800 <= ord(char) <= 0xDFFF for char in address)
                or len(address.encode("utf-16-le")) > 512):
            raise invalid
        lat, lon = payload.latitude_e6, payload.longitude_e6
        # Retain the original optional-coordinate admission shape.
        if lat is not None or lon is not None:  # noqa: SIM102
            if (not address or type(lat) is not int or type(lon) is not int
                    or not -90_000_000 <= lat <= 90_000_000
                    or not -180_000_000 <= lon <= 180_000_000):
                raise invalid
        values = {"address": address, "latitude_e6": lat, "longitude_e6": lon}
        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            current = self.get(actor)
            if not current["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Business locations require Premium.")
            if payload.revision != current["revision"]:
                raise ServiceError(ErrorCode.BUSINESS_LOCATION_CONFLICT, "The location changed on another device.")
            if all(current[key] == value for key, value in values.items()):
                return current, False
            previous = self._state.account_features[actor]
            self._state.account_features[actor] = {**previous, "business_location": {**values, "revision": payload.revision + 1}}
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001 - Restore staged features for any save failure.
                self._state.account_features[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "The location could not be saved.") from None
            return self.get(actor), True
