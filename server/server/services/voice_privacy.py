from __future__ import annotations

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


class VoicePrivacyService:
    def __init__(self, state: InMemoryState):
        self._state = state

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            rule = self._state.account_settings.get(actor, {}).get("voice_privacy", {})
            premium = bool(self._state.account_features.get(actor, {}).get("premium"))
            return {
                "revision": rule.get("revision", 0),
                "audience": rule.get("audience", "everybody") if premium else "everybody",
                "always": list(rule.get("always", ())) if premium else [],
                "never": list(rule.get("never", ())) if premium else [],
                "premium": premium,
            }

    def update(self, actor: str, revision: int, audience: str, always: list[str], never: list[str]) -> tuple[dict, bool]:
        if (type(revision) is not int or revision < 0 or audience not in ("everybody", "contacts", "nobody")
                or any(not isinstance(group, list) or len(group) > 100
                       or any(not isinstance(user, str) or user == actor or user not in self._state.users for user in group)
                       for group in (always, never))):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if len(set(always) | set(never)) != len(always) + len(never):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Each account can appear in one exception list.")

        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            original = self.get(actor)
            if not original["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Changing voice message privacy requires Premium.")
            if revision != original["revision"]:
                raise ServiceError(ErrorCode.VOICE_PRIVACY_CONFLICT, "Voice message privacy was changed on another device.")
            rule = {"audience": audience, "always": sorted(always), "never": sorted(never), "revision": revision}
            if all(value == original[key] for key, value in rule.items()):
                return original, False
            before = self._state.account_settings.get(actor)
            rule["revision"] += 1
            self._state.account_settings[actor] = {**(before or {}), "voice_privacy": rule}
            try:
                self._state.save_runtime_state()
            except Exception:
                if before is None:
                    self._state.account_settings.pop(actor, None)
                else:
                    self._state.account_settings[actor] = before
                raise ServiceError(ErrorCode.UNKNOWN, "Voice message privacy could not be saved.") from None
            return self.get(actor), True

    def require_delivery(self, recipient: str, sender: str) -> None:
        rule = self.get(recipient)
        if sender in rule["never"]:
            raise ServiceError(ErrorCode.VOICE_MESSAGES_RESTRICTED, "This user restricts voice and video messages.")
        if sender in rule["always"] or rule["audience"] == "everybody":
            return
        if rule["audience"] == "contacts":
            with self._state.contacts_lock:
                if sender in self._state.contacts.get(recipient, ()):
                    return
        raise ServiceError(ErrorCode.VOICE_MESSAGES_RESTRICTED, "This user restricts voice and video messages.")
