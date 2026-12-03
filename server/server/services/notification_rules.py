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
        return {"revision": source.get("revision", 0), "categories": categories,
                "exceptions": deepcopy(source.get("exceptions", {})),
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
            result["exceptions"] = [{"conversation_id": peer, **result["exceptions"][peer]} for peer in sorted(valid)]
            return result

    def update(self, viewer: str, expected_revision: int, category: str, enabled: bool | None,
               changes: list[dict], now_ms: int, category_muted_until_ms: int | None = None,
               clear_exceptions: bool = False) -> dict:
        if (type(expected_revision) is not int or not isinstance(category, str)
                or (enabled is not None and type(enabled) is not bool)
                or type(clear_exceptions) is not bool or not isinstance(changes, list) or len(changes) > 100):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        category_action = enabled is not None or category_muted_until_ms is not None or clear_exceptions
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
                preview = change.get("preview_enabled")
                if ((muted_until is not None and (type(muted_until) is not int or muted_until not in (-1, 0)
                        and not now_ms < muted_until <= now_ms + 366 * 86400 * 1000))
                        or type(sound) is not bool or (preview is not None and type(preview) is not bool)):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                result["exceptions"][peer] = {"category": self.category(conversation), "muted_until_ms": muted_until,
                                                "sound_enabled": sound, "preview_enabled": preview}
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
        if override is None:
            return category_enabled, True, preview
        until = override["muted_until_ms"]
        enabled = until == 0 or (until is None or 0 < until <= now_ms) and category_enabled
        return enabled, override["sound_enabled"], preview and override.get("preview_enabled") is not False
