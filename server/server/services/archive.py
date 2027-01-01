"""Per-account archive rules and their effects on incoming conversations."""
from __future__ import annotations

import logging
from collections.abc import Callable, Iterator
from contextlib import contextmanager

from ..protocol import (
    ArchiveSettingsResponsePayload,
    ConversationPreferencesChangedPayload,
    ErrorCode,
    ServiceError,
)
from ..state import ConversationMuteEntry, ConversationRecord, InMemoryState
from .conversation_preferences import (
    advance_preference_version,
    restore_preference_version,
)
from .notification_rules import NotificationRulesService

_POLICIES = ("any_unmuted", "not_in_folders_unmuted", "none")
logger = logging.getLogger(__name__)


class ArchiveService:
    def __init__(
        self, state: InMemoryState,
        *, on_notification_rules_changed: Callable[[str, dict], None] | None = None,
    ) -> None:
        self._state = state
        self._on_notification_rules_changed = on_notification_rules_changed

    def get(self, user_id: str) -> ArchiveSettingsResponsePayload:
        with self._state.account_settings_lock:
            return self._settings(self._state.account_settings.get(user_id, {}))

    def update(self, user_id: str, revision: int, policy: str, auto_archive: bool) -> tuple[ArchiveSettingsResponsePayload, bool]:
        if type(revision) is not int or revision < 0 or policy not in _POLICIES or type(auto_archive) is not bool:
            raise ServiceError(ErrorCode.INVALID_ARCHIVE_SETTINGS)
        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            previous = self._state.account_settings.get(user_id)
            settings = dict(previous or {})
            current = self._settings(settings)
            if revision != current.revision:
                raise ServiceError(ErrorCode.ARCHIVE_SETTINGS_CONFLICT)
            if policy == current.unarchive_policy and auto_archive == current.archive_and_mute:
                return current, False
            settings["archive_revision"] = revision + 1
            settings["unarchive_policy"] = policy
            settings["archive_and_mute"] = auto_archive
            self._state.account_settings[user_id] = settings
            try:
                self._state.save_runtime_state()
            except Exception:  # noqa: BLE001 - Restore staged settings for any save failure.
                if previous is None:
                    self._state.account_settings.pop(user_id, None)
                else:
                    self._state.account_settings[user_id] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save archive settings. Try again.") from None
            return self._settings(settings), True


    @contextmanager
    def incoming_message(
        self, conversation: ConversationRecord, sender: str, *, first: bool,
        now_ms: int, invited_user_ids: list[str] | None = None,
    ) -> Iterator[dict[str, ConversationPreferencesChangedPayload]]:
        conversation_id = conversation.conversation_id
        changes = {}
        snapshots = {}
        changed_rules = set()
        committed_rules = {}
        rules_service = NotificationRulesService(self._state)
        with (
            self._state.conversation_preferences_lock,
            self._state.contacts_lock,
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            try:
                recipients = conversation.participant_user_ids if invited_user_ids is None else invited_user_ids
                for user in recipients:
                    if user == sender:
                        continue
                    archived = conversation_id in self._state.archived_conversations.get(user, ())
                    entry = self._state.conversation_mutes.get((user, conversation_id))
                    mute = entry.muted_until_ms if entry and (entry.muted_until_ms < 0 or entry.muted_until_ms > now_ms) else 0
                    value = self._incoming_flags(
                        conversation, user, sender, first, archived, mute, invited=invited_user_ids is not None,
                    )
                    if value == (archived, mute):
                        continue
                    previous_account = self._state.account_settings.get(user)
                    snapshots[user] = (
                        archived, entry,
                        self._state.conversation_preference_versions.get((user, conversation_id)),
                        previous_account,
                    )
                    self._set_archived(user, conversation_id, value[0])
                    if value[1] != mute:
                        updated_account = rules_service.with_automatic_mute_revision(user, conversation, now_ms)
                        if updated_account != (previous_account or {}):
                            self._state.account_settings[user] = updated_account
                            changed_rules.add(user)
                        self._state.conversation_mutes[(user, conversation_id)] = ConversationMuteEntry(
                            user_id=user, conversation_id=conversation_id, muted_until_ms=value[1],
                        )
                    advance_preference_version(self._state, user, conversation_id)
                    changes[user] = ConversationPreferencesChangedPayload(conversation_id, value[0], value[1])
                yield changes
                for user in sorted(changed_rules):
                    committed_rules[user] = rules_service.get(user)
            except Exception:  # Restore all staged domains before releasing guards.
                for user, (archived, entry, previous_version, previous_account) in snapshots.items():
                    restore_preference_version(self._state, user, conversation_id, previous_version)
                    self._set_archived(user, conversation_id, archived)
                    if entry is None:
                        self._state.conversation_mutes.pop((user, conversation_id), None)
                    else:
                        self._state.conversation_mutes[(user, conversation_id)] = entry
                    if previous_account is None:
                        self._state.account_settings.pop(user, None)
                    else:
                        self._state.account_settings[user] = previous_account
                raise
        if self._on_notification_rules_changed is not None:
            for user, rules in committed_rules.items():
                try:
                    self._on_notification_rules_changed(user, rules)
                except Exception:  # Publication failure cannot roll back committed data.
                    logger.exception("Could not publish committed notification rules for account %s", user)

    def _incoming_flags(self, conversation: ConversationRecord, user: str, sender: str, first: bool,
                        archived: bool, mute: int, *, invited: bool) -> tuple[bool, int]:
        with self._state.account_settings_lock:
            settings = self._state.account_settings.get(user, {})
            policy = self._settings(settings)
            with self._state.contacts_lock:
                contact = sender in self._state.contacts.get(user, ())
            direct = (conversation.effective_peer_kind == "user" and len(conversation.participant_user_ids) == 2)
            if (invited or (first and direct)) and policy.archive_and_mute and not contact:
                return True, mute if mute < 0 else -1
            if invited or not archived or mute or policy.unarchive_policy == "none":
                return archived, mute
            if policy.unarchive_policy == "not_in_folders_unmuted":
                category = ("contacts" if contact else "non_contacts") if direct else {
                    "group": "groups", "channel": "channels", "bot": "bots",
                }.get(conversation.effective_peer_kind, "")
                if any(self._in_folder(folder, conversation.conversation_id, category)
                       for folder in settings.get("chat_folders", ())):
                    return archived, mute
            return False, mute

    @staticmethod
    def _in_folder(folder: dict, conversation_id: str, category: str) -> bool:
        if conversation_id in folder["excluded_conversation_ids"]:
            return False
        if conversation_id in folder["included_conversation_ids"]:
            return True
        return not folder["exclude_archived"] and category in folder["categories"]

    def _set_archived(self, user: str, conversation_id: str, archived: bool) -> None:
        if archived:
            self._state.archived_conversations.setdefault(user, set()).add(conversation_id)
        else:
            bag = self._state.archived_conversations.get(user)
            if bag is not None:
                bag.discard(conversation_id)
                if not bag:
                    self._state.archived_conversations.pop(user, None)

    @staticmethod
    def _settings(settings: dict) -> ArchiveSettingsResponsePayload:
        return ArchiveSettingsResponsePayload(
            int(settings.get("archive_revision", 0)),
            str(settings.get("unarchive_policy", "any_unmuted")),
            settings.get("archive_and_mute") is True,
        )
