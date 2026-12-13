from __future__ import annotations

import unicodedata
import re

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


class EmojiStatusService:
    def __init__(self, state: InMemoryState):
        self._state = state

    def get(self, viewer: str, now_ms: int) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(viewer, {})
            status = self._stored(features)
            expiry = status.get("expires_at_ms", 0)
            active = expiry == 0 or expiry > now_ms
            return {"text": status.get("text", "") if active else "", "expires_at_ms": expiry if active else 0,
                    "revision": status.get("revision", 0), "premium": bool(features.get("premium", False))}

    def published(self, actor: str, now_ms: int) -> dict:
        status = self.get(actor, now_ms)
        if not status["premium"]:
            return {"text": "", "expires_at_ms": 0}
        return {"text": status["text"], "expires_at_ms": status["expires_at_ms"]}

    @staticmethod
    def _emoji(text: str) -> bool:
        if not text or len(text.encode("utf-16-le", errors="surrogatepass")) > 32:
            return False
        if re.fullmatch(r"[0-9#*]\ufe0f?\u20e3", text):
            return True
        has_symbol = False
        for char in text:
            cp = ord(char)
            if ((0x1F000 <= cp <= 0x1FAFF or 0x2300 <= cp <= 0x27FF or cp in (0xA9, 0xAE, 0x2122, 0x3030, 0x303D))
                    and unicodedata.category(char).startswith("S")):
                has_symbol = True
            elif cp not in (0x200D, 0xFE0E, 0xFE0F, 0x20E3) and not 0x1F3FB <= cp <= 0x1F3FF:
                return False
        return has_symbol

    def _stored(self, features: dict) -> dict:
        if "emoji_status_v2" in features:
            return features["emoji_status_v2"]
        legacy = features.get("emoji_status")
        return {"text": legacy} if isinstance(legacy, str) and self._emoji(legacy) else {}

    def prepare_update(
        self, previous: dict | None, text: str, duration_seconds: int, revision: int, now_ms: int,
    ) -> tuple[dict, bool]:
        """Prepare a feature copy without saving; the caller owns account_settings_lock."""
        if (not isinstance(text, str) or type(duration_seconds) is not int
                or not 0 <= duration_seconds <= 8_035_200 or type(revision) is not int
                or (text and not self._emoji(text)) or (not text and duration_seconds)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose an emoji and a valid duration.")
        features = dict(previous or {})
        status = self._stored(features)
        if status.get("revision", 0) != revision:
            raise ServiceError(ErrorCode.EMOJI_STATUS_CONFLICT)
        if text and not features.get("premium", False):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Setting an emoji status requires Premium.")
        expires = now_ms + duration_seconds * 1000 if duration_seconds else 0
        changed = (text, expires) != (status.get("text", ""), status.get("expires_at_ms", 0))
        if changed:
            features["emoji_status_v2"] = {"text": text, "expires_at_ms": expires, "revision": revision + 1}
        return features, changed

    def update(self, viewer: str, text: str, duration_seconds: int, revision: int, now_ms: int) -> dict:
        with self._state.account_settings_lock:
            before = self._state.account_features.get(viewer)
            features, changed = self.prepare_update(before, text, duration_seconds, revision, now_ms)
            if changed:
                with self._state.persistence_guard():
                    self._state.account_features[viewer] = features
                    try:
                        self._state.save_runtime_state()
                    except Exception:
                        if before is None:
                            del self._state.account_features[viewer]
                        else:
                            self._state.account_features[viewer] = before
                        raise ServiceError(ErrorCode.UNKNOWN, "The emoji status could not be saved.") from None
            return self.get(viewer, now_ms)
