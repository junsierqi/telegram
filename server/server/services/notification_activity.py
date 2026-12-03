"""Owner-only projection and policy for activity persisted in real messages."""
from __future__ import annotations

from dataclasses import asdict
import time
from typing import Callable

from ..notification_activity import NotificationActivityRecord
from ..state import ConversationRecord, InMemoryState, TOMBSTONE_USER_ID
from .notification_rules import NotificationRulesService
from .reaction_notifications import ReactionNotificationSettingsService


class NotificationActivityService:
    def __init__(self, state: InMemoryState, *, clock: Callable[[], float] | None = None) -> None:
        self._state = state
        self._clock = clock or time.time
        self._settings = ReactionNotificationSettingsService(state)
        self._rules = NotificationRulesService(state)

    def now_ms(self) -> int:
        return int(self._clock() * 1000)

    def _policy(self, owner: str, record: NotificationActivityRecord) -> tuple[bool, bool, bool]:
        with self._state.contacts_lock, self._state.account_settings_lock:
            settings = self._settings.get(owner)
            source = settings["poll_votes_from" if record.kind == "poll_vote" else "messages_from"]
            allowed = bool(source) and (source == 2 or record.actor_user_id in self._state.contacts.get(owner, []))
            blocked = any(item.target_user_id == record.actor_user_id
                          for item in self._state.blocked_users.get(owner, []))
            account = self._state.account_settings.get(owner, {})
            now_ms = int(self._clock() * 1000)
            actor_peer = next((peer for peer in self._state.conversations.values()
                               if peer.effective_peer_kind == "user"
                               and set(peer.participant_user_ids) == {owner, record.actor_user_id}), None)
            if actor_peer is not None:
                enabled, _, previews = self._rules.effective(owner, actor_peer, now_ms)
            else:
                rules = account.get("notification_rules", {})
                enabled = (bool(account.get("notifications_enabled", True))
                           and bool(rules.get("categories", {}).get("private", True))
                           and rules.get("category_mutes", {}).get("private", 0) <= now_ms)
                previews = bool(account.get("message_preview_enabled", True))
            return bool(record.unread and allowed and not blocked and enabled), settings["show_previews"], previews

    def project(self, owner: str, conversation: ConversationRecord, message: dict,
                record: NotificationActivityRecord, *, notify: bool = False) -> dict | None:
        if (owner != message.get("sender_user_id") or owner not in self._state.users
                or owner not in conversation.participant_user_ids
                or message.get("deleted") or message.get("scheduled")):
            return None
        actor = self._state.users.get(record.actor_user_id)
        if actor is None or record.actor_user_id == TOMBSTONE_USER_ID:
            return None
        eligible, show_sender, show_preview = self._policy(owner, record)
        attachment = self._state.attachments.get(message.get("attachment_id", ""))
        result = asdict(record)
        result.pop("attention")
        result.update({
            "conversation_id": conversation.conversation_id,
            "message_id": message["message_id"],
            "actor_display_name": self._state.contact_aliases.get(owner, {}).get(
                record.actor_user_id, actor.public_display_name),
            "can_notify": eligible,
            "notify": bool(notify and eligible and record.attention),
            "show_sender": show_sender,
            "show_preview": show_preview,
            "target_text": str(message.get("text", "")),
            "target_formatting": message.get("formatting") or {},
            "target_mime_type": attachment.mime_type if attachment else str(message.get("mime_type", "")),
            "target_filename": attachment.filename if attachment else str(message.get("filename", "")),
            "target_document_media": message.get("document_media"),
            "target_contact_card": message.get("contact_card"),
            "poll_question": "",
            "poll_option": "",
            "poll_quiz": False,
        })
        poll = message.get("poll")
        if isinstance(poll, dict):
            result["poll_question"] = str(message.get("text", ""))
            result["poll_quiz"] = bool(poll.get("correct_options"))
            options = poll.get("options", [])
            if 0 <= record.option_index < len(options):
                result["poll_option"] = str(options[record.option_index])
            if record.kind == "poll_vote" and (not poll.get("public_votes")
                    or (poll.get("hide_results") and not poll.get("closed"))):
                return None
        return result
