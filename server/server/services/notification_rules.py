from __future__ import annotations

import time
from copy import deepcopy

from ..protocol import ErrorCode, ServiceError
from ..state import ConversationRecord, InMemoryState
from .notification_mute import (
    conversation_category,
    project_peer_mutes,
    save_notification_mutes,
)

CATEGORIES = ("private", "groups", "channels")


class NotificationRulesService:
    def __init__(self, state: InMemoryState):
        self._state = state

    @staticmethod
    def category(conversation: ConversationRecord) -> str:
        return conversation_category(conversation)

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

    def with_automatic_mute_revision(
        self, viewer: str, conversation: ConversationRecord, now_ms: int,
    ) -> dict:
        """Prepare account data for the caller's existing locked save transaction."""
        account = self._state.account_settings.get(viewer, {})
        original = project_peer_mutes(self._state, viewer, self._rules(account), now_ms)
        result = deepcopy(original)
        entry = result["exceptions"].setdefault(conversation.conversation_id, {
            "category": self.category(conversation), "muted_until_ms": None,
            "sound_enabled": True, "inherit_sound": True, "preview_enabled": None,
        })
        entry["muted_until_ms"] = -1
        if result == original:
            return account
        if result["revision"] >= 2_147_483_647:
            raise ServiceError(ErrorCode.UNKNOWN, "Notification settings version is unavailable.")
        result["revision"] += 1
        return {**account, "notification_rules": result}

    def with_account_preferences_revision(self, previous: dict | None, updated: dict) -> dict:
        """Prepare account data inside the caller's existing locked save transaction."""
        result = dict(updated)
        keys = ("notifications_enabled", "message_preview_enabled")
        if any(bool(updated.get(key, True)) != bool((previous or {}).get(key, True)) for key in keys):
            rules = self._rules(updated)
            rules["revision"] += 1
            result["notification_rules"] = rules
        return result

    def actor_policy(self, viewer: str, sender: str, now_ms: int) -> dict[str, str | bool | int]:
        if not isinstance(sender, str) or not sender:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock, self._state.persistence_guard():
            if viewer not in self._state.users or sender not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            account = self._state.account_settings.get(viewer, {})
            rules = self._rules(account)
            if viewer == sender:
                return {"sender_user_id": sender, "enabled": bool(account.get("notifications_enabled", True)),
                        "revision": rules["revision"], "next_change_ms": 0}
            conversation = min((peer for peer in self._state.conversations.copy().values()
                                if peer.effective_peer_kind == "user"
                                and set(peer.participant_user_ids) == {viewer, sender}),
                               key=lambda peer: peer.conversation_id, default=None)
            if conversation is None:
                # A policy value, never a newly opened or persisted dialog.
                conversation = ConversationRecord(
                    conversation_id="", participant_user_ids=[viewer, sender], peer_kind="user",
                )
            enabled, _, _ = self.effective(viewer, conversation, now_ms)
            entry = rules["exceptions"].get(conversation.conversation_id, {})
            explicit = self._state.conversation_mutes.get((viewer, conversation.conversation_id))
            deadlines = [rules["category_mutes"].get("private", 0), entry.get("muted_until_ms"),
                         explicit.muted_until_ms if explicit else 0]
            next_change = min((until for until in deadlines if type(until) is int and until > now_ms), default=0)
            return {"sender_user_id": sender, "enabled": enabled, "revision": rules["revision"],
                    "next_change_ms": next_change}

    def get(self, viewer: str) -> dict:
        with self._state.account_settings_lock:
            account = self._state.account_settings.get(viewer, {})
            result = project_peer_mutes(
                self._state, viewer, self._rules(account), int(time.time() * 1000))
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
        with (
            self._state.conversation_preferences_lock,
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            current = self._state.account_settings.get(viewer)
            original = project_peer_mutes(self._state, viewer, self._rules(current or {}), now_ms)
            result = deepcopy(original)
            affected = set()
            if result["revision"] != expected_revision:
                raise ServiceError(ErrorCode.NOTIFICATION_RULES_CONFLICT)
            if clear_exceptions:
                affected.update(peer for peer, rule in result["exceptions"].items()
                                if rule["category"] == category)
                result["exceptions"] = {peer: rule for peer, rule in result["exceptions"].items() if rule["category"] != category}
            seen = set()
            for change in changes:
                if not isinstance(change, dict):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                peer = change.get("conversation_id")
                if not isinstance(peer, str) or not peer or peer in seen:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                seen.add(peer)
                affected.add(peer)
                if change.get("remove") is True:
                    result["exceptions"].pop(peer, None)
                    continue
                conversation = self._state.conversations.get(peer)
                if conversation is None or viewer not in conversation.participant_user_ids or (
                        conversation.effective_peer_kind == "user" and len(conversation.participant_user_ids) == 1):
                    raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
                previous = result["exceptions"].get(peer, {})
                muted_until = change.get("muted_until_ms")
                sound = change.get("sound_enabled")
                inherit_sound = change.get("inherit_sound", False)
                preview = change.get("preview_enabled")
                previous_until = previous.get("muted_until_ms")
                valid_until = (muted_until is None or type(muted_until) is int and (
                    muted_until in (-1, 0)
                    or now_ms < muted_until <= now_ms + 366 * 86400 * 1000
                    or (type(previous_until) is int and muted_until > 0
                        and muted_until == previous_until)
                ))
                if (not valid_until
                        or type(sound) is not bool or type(inherit_sound) is not bool
                        or (preview is not None and type(preview) is not bool)):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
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
            mute_updates = {
                peer: result["exceptions"].get(peer, {}).get("muted_until_ms")
                for peer in affected
                if peer not in result["exceptions"]
                or result["exceptions"][peer].get("muted_until_ms")
                != original["exceptions"].get(peer, {}).get("muted_until_ms")
            }
            save_notification_mutes(self._state, viewer, current, original, result, mute_updates)
            return self.get(viewer)

    def set_peer_mute(self, viewer: str, peer: str, until: int, now_ms: int) -> None:
        with (
            self._state.conversation_preferences_lock,
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            conversation = self._state.conversations.get(peer)
            if conversation is None:
                raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
            if viewer not in conversation.participant_user_ids:
                raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
            current = self._state.account_settings.get(viewer)
            original = project_peer_mutes(self._state, viewer, self._rules(current or {}), now_ms)
            result = deepcopy(original)
            category = self.category(conversation)
            single_self = (conversation.effective_peer_kind == "user"
                           and len(conversation.participant_user_ids) == 1)
            inherited_enabled = (result["categories"][category]
                                 and result["category_mutes"].get(category, 0) <= now_ms)
            if not single_self and (until != 0 or peer in result["exceptions"] or not inherited_enabled):
                entry = result["exceptions"].setdefault(peer, {
                    "category": category, "muted_until_ms": None,
                    "sound_enabled": True, "inherit_sound": True, "preview_enabled": None,
                })
                entry["muted_until_ms"] = -1 if until < 0 else until
            save_notification_mutes(
                self._state, viewer, current, original, result, {peer: until},
                preserve_legacy_negative=False,
            )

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
        enabled = category_enabled if until is None else until == 0 or 0 < until <= now_ms
        sound = category_sound if override.get("inherit_sound", False) else override["sound_enabled"]
        return enabled, sound, preview and override.get("preview_enabled") is not False
