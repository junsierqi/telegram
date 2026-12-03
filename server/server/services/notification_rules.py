from __future__ import annotations

from copy import deepcopy

from ..protocol import ErrorCode, ServiceError
from ..state import ConversationRecord, InMemoryState


CATEGORIES = ("private", "groups", "channels")


class NotificationRulesService:
    def __init__(self, state: InMemoryState):
        self._state = state

    @staticmethod
    def category(conversation: ConversationRecord) -> str:
        return {"group": "groups", "channel": "channels"}.get(conversation.effective_peer_kind, "private")

    def _rules(self, account: dict) -> dict:
        source = account.get("notification_rules", {})
        categories = {category: source.get("categories", {}).get(category, True) for category in CATEGORIES}
        sounds = {category: source.get("category_sounds", {}).get(category, True) for category in CATEGORIES}
        exceptions = deepcopy(source.get("exceptions", {}))
        for entry in exceptions.values():
            entry.setdefault("inherit_sound", False)
        return {"revision": source.get("revision", 0), "categories": categories,
                "category_sounds": sounds, "category_tones": dict(source.get("category_tones", {})),
                "exceptions": exceptions,
                "category_mutes": dict(source.get("category_mutes", {}))}

    def with_account_preferences_revision(self, previous: dict | None, updated: dict) -> dict:
        """Prepare account data inside the caller's existing locked save transaction."""
        result = dict(updated)
        keys = ("notifications_enabled", "message_preview_enabled")
        if any(bool(updated.get(key, True)) != bool((previous or {}).get(key, True)) for key in keys):
            rules = self._rules(updated)
            rules["revision"] += 1
            result["notification_rules"] = rules
        return result

    def get(self, viewer: str) -> dict:
        with self._state.account_settings_lock:
            account = self._state.account_settings.get(viewer, {})
            result = self._rules(account)
            result["account_enabled"] = bool(account.get("notifications_enabled", True))
            result["account_previews"] = bool(account.get("message_preview_enabled", True))
            valid = [peer for peer in result["exceptions"]
                     if (conversation := self._state.conversations.get(peer)) is not None and viewer in conversation.participant_user_ids]
            entries = []
            for peer in sorted(valid):
                entry = {"conversation_id": peer, **result["exceptions"][peer]}
                if entry["inherit_sound"]:
                    entry["sound_enabled"] = result["category_sounds"].get(entry["category"], True)
                entries.append(entry)
            result["exceptions"] = entries
            if not result["category_tones"]:
                result.pop("category_tones")
            return result

    def update(self, viewer: str, expected_revision: int, category: str, enabled: bool | None,
               changes: list[dict], now_ms: int, category_muted_until_ms: int | None = None,
               clear_exceptions: bool = False, category_sound_enabled: bool | None = None,
               category_tone_id: str | None = None) -> dict:
        if (type(expected_revision) is not int or not isinstance(category, str)
                or (enabled is not None and type(enabled) is not bool)
                or (category_sound_enabled is not None and type(category_sound_enabled) is not bool)
                or type(clear_exceptions) is not bool or not isinstance(changes, list) or len(changes) > 100):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        category_action = (enabled is not None or category_muted_until_ms is not None or clear_exceptions
                           or category_sound_enabled is not None or category_tone_id is not None)
        if ((category_action and category not in CATEGORIES)
                or (not category_action and (category or not changes))
                or (category_muted_until_ms is not None and (
                    enabled is not None or type(category_muted_until_ms) is not int
                    or (category_muted_until_ms != 0 and not now_ms < category_muted_until_ms <= now_ms + 366 * 86400 * 1000)))
                or (clear_exceptions and changes)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock:
            current = self._state.account_settings.get(viewer)
            result = self._rules(current or {})
            if result["revision"] != expected_revision:
                raise ServiceError(ErrorCode.NOTIFICATION_RULES_CONFLICT)
            if clear_exceptions:
                result["exceptions"] = {peer: rule for peer, rule in result["exceptions"].items() if rule["category"] != category}
            seen = set()
            for change in changes:
                if not isinstance(change, dict):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                peer = change.get("conversation_id")
                if not isinstance(peer, str) or not peer or peer in seen:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                seen.add(peer)
                if change.get("remove") is True:
                    result["exceptions"].pop(peer, None)
                    continue
                conversation = self._state.conversations.get(peer)
                if conversation is None or viewer not in conversation.participant_user_ids or (
                        conversation.effective_peer_kind == "user" and len(conversation.participant_user_ids) == 1):
                    raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
                muted_until = change.get("muted_until_ms")
                sound = change.get("sound_enabled")
                inherit_sound = change.get("inherit_sound", False)
                preview = change.get("preview_enabled")
                if ((muted_until is not None and (type(muted_until) is not int or muted_until not in (-1, 0)
                        and not now_ms < muted_until <= now_ms + 366 * 86400 * 1000))
                        or type(sound) is not bool or type(inherit_sound) is not bool
                        or (preview is not None and type(preview) is not bool)):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                previous = result["exceptions"].get(peer, {})
                result["exceptions"][peer] = {"category": self.category(conversation), "muted_until_ms": muted_until,
                                                "sound_enabled": sound, "inherit_sound": inherit_sound,
                                                "preview_enabled": preview}
                tone_id = change.get("tone_id")
                if "tone_id" in change:
                    self._check_tone(viewer, tone_id)
                    if tone_id and (inherit_sound or not sound):
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                else:
                    tone_id = previous.get("tone_id", "") if sound and not inherit_sound else ""
                if tone_id:
                    result["exceptions"][peer]["tone_id"] = tone_id
            if category_sound_enabled is not None:
                result["category_sounds"][category] = category_sound_enabled
                result["category_tones"].pop(category, None)
            if category_tone_id is not None:
                self._check_tone(viewer, category_tone_id)
                if category_tone_id and category_sound_enabled is False:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                result["category_sounds"][category] = category_sound_enabled is not False
                if category_tone_id:
                    result["category_tones"][category] = category_tone_id
                else:
                    result["category_tones"].pop(category, None)
            if enabled is not None:
                result["categories"][category] = enabled
                result["category_mutes"].pop(category, None)
            elif category_muted_until_ms is not None:
                if category_muted_until_ms:
                    result["categories"][category] = True
                    result["category_mutes"][category] = category_muted_until_ms
                else:
                    result["category_mutes"].pop(category, None)
            original = self._rules(current or {})
            if result != original:
                if result["revision"] >= 2_147_483_647:
                    raise ServiceError(ErrorCode.UNKNOWN, "Notification settings version is unavailable.")
                with self._state.persistence_guard():
                    result["revision"] += 1
                    self._state.account_settings[viewer] = {**(current or {}), "notification_rules": result}
                    try:
                        self._state.save_runtime_state()
                    except Exception:
                        if current is None:
                            self._state.account_settings.pop(viewer, None)
                        else:
                            self._state.account_settings[viewer] = current
                        raise ServiceError(ErrorCode.UNKNOWN, "Notification settings could not be saved.") from None
            return self.get(viewer)

    def _check_tone(self, viewer: str, tone_id: str) -> None:
        if not isinstance(tone_id, str) or len(tone_id) > 128:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if tone_id:
            record = self._state.notification_tones.get(tone_id)
            if record is None or record.user_id != viewer:
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_NOT_FOUND)

    def delivery_policy(self, viewer: str, conversation: ConversationRecord, now_ms: int) -> tuple[bool, bool, bool, str]:
        with self._state.account_settings_lock:
            enabled, sound, preview = self.effective(viewer, conversation, now_ms)
            if not enabled or not sound:
                return enabled, sound, preview, ""
            rules = self._state.account_settings.get(viewer, {}).get("notification_rules", {})
            category = self.category(conversation)
            exception = rules.get("exceptions", {}).get(conversation.conversation_id)
            tone_id = (exception.get("tone_id", "") if exception and not exception.get("inherit_sound", False)
                       else rules.get("category_tones", {}).get(category, ""))
            record = self._state.notification_tones.get(tone_id)
            return enabled, sound, preview, tone_id if record and record.user_id == viewer else ""

    def effective(self, viewer: str, conversation: ConversationRecord, now_ms: int) -> tuple[bool, bool, bool]:
        account = self._state.account_settings.get(viewer, {})
        preview = bool(account.get("message_preview_enabled", True))
        if not account.get("notifications_enabled", True):
            return False, False, preview
        mute = self._state.conversation_mutes.get((viewer, conversation.conversation_id))
        if mute and (mute.muted_until_ms < 0 or mute.muted_until_ms > now_ms):
            return False, False, preview
        rules = account.get("notification_rules", {})
        category = self.category(conversation)
        category_enabled = bool(rules.get("categories", {}).get(category, True)) and (
            rules.get("category_mutes", {}).get(category, 0) <= now_ms
        )
        override = rules.get("exceptions", {}).get(conversation.conversation_id)
        category_sound = bool(rules.get("category_sounds", {}).get(category, True))
        if override is None:
            return category_enabled, category_sound, preview
        until = override["muted_until_ms"]
        enabled = until == 0 or (until is None or 0 < until <= now_ms) and category_enabled
        sound = category_sound if override.get("inherit_sound", False) else override["sound_enabled"]
        return enabled, sound, preview and override.get("preview_enabled") is not False
