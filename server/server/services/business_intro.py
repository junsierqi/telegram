from __future__ import annotations

from ..protocol import BusinessIntroUpdateRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState

GREETING_ICONS = ("👋", "😊", "☀️", "🎉", "🤝", "💬")


def _normalize_text(value: object, limit: int, *, multiline: bool = False) -> str:
    if isinstance(value, str):
        text = value.strip().replace("\r\n", "\n")
        if (len(text) <= limit and not any((ord(char) < 32 and not (multiline and char == "\n"))
                                         or 0xD800 <= ord(char) <= 0xDFFF for char in text)
                and len(text.encode("utf-16-le")) <= limit * 2):
            return text
    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, f"Use at most {limit} characters for this field.")


class BusinessIntroService:
    def __init__(self, state: InMemoryState):
        self._state = state

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            return {
                "title": "", "description": "", "greeting_icon": "", "revision": 0,
                **features.get("business_intro", {}),
                "premium": bool(features.get("premium")), "greeting_icons": list(GREETING_ICONS),
            }

    def published(self, actor: str) -> dict:
        current = self.get(actor)
        if not current["premium"]:
            return {}
        return {key: current[key] for key in ("title", "description", "greeting_icon") if current[key]}

    def update(self, actor: str, payload: BusinessIntroUpdateRequestPayload) -> tuple[dict, bool]:
        icon = payload.greeting_icon
        if (not isinstance(icon, str) or (icon and icon not in GREETING_ICONS)
                or type(payload.revision) is not int or payload.revision < 0):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a greeting icon.")
        values = {"title": _normalize_text(payload.title, 32),
                  "description": _normalize_text(payload.description, 70, multiline=True), "greeting_icon": icon}
        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            current = self.get(actor)
            if not current["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "The Business start page requires Premium.")
            if payload.revision != current["revision"]:
                raise ServiceError(ErrorCode.BUSINESS_INTRO_CONFLICT, "The start page changed on another device.")
            if all(current[key] == value for key, value in values.items()):
                return current, False
            previous = self._state.account_features[actor]
            self._state.account_features[actor] = {**previous, "business_intro": {**values, "revision": payload.revision + 1}}
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001 - Restore staged features for any save failure.
                self._state.account_features[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "The start page could not be saved.") from None
            return self.get(actor), True
