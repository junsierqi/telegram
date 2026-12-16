"""Account lifecycle service (M95) — GDPR-style export + delete.

Two RPC entry points (post-authenticated only):

  ACCOUNT_EXPORT_REQUEST  -> read-only snapshot of the viewer's account
                              metadata, visible authored messages and calls.
  ACCOUNT_DELETE_REQUEST  -> verify password + (optional) TOTP, then scrub
                              the user, sessions, devices, push tokens,
                              and replace authored messages with a
                              "Deleted Account" tombstone (Telegram
                              behavior: messages stay so other peers
                              keep their conversation history).

Returned counts are useful for client UX ("we removed N messages"). The
worst-case mutation surface is bounded by the user's own footprint, so
this runs in O(N) over the user's data.
"""
from __future__ import annotations

import logging
import time
from copy import copy, deepcopy
from contextlib import AbstractContextManager
from dataclasses import asdict, replace
from typing import Callable, Optional

from ..crypto import verify_password
from ..notification_activity import ACTIVITY_KEY
from ..pin_actions import pin_action_payload
from ..message_pins import erase_private_pin_owner, is_private_pin_peer, pinned_for_viewer
from ..protocol import AccountInactivityResponsePayload, CallStatePayload, ErrorCode, ServiceError
from ..state import InMemoryState, TOMBSTONE_USER_ID
from ..sticker_library import (
    account_sticker_ids, prune_sticker_assets, status_recent_sticker_ids, status_sticker_ids,
)
from .attachment_store import message_attachment_ids
from ..business_bot_runtime import BUSINESS_BOT_RUNTIME_FEATURE
from .business_bots import (
    BUSINESS_BOTS_FEATURE, BUSINESS_BOT_CHATS_FEATURE, remove_business_bot_references,
)
from .quick_reply_media import MEDIA_FEATURE, quick_reply_media_metadata
from .conference_invitation import ConferenceInvitationService
from .call_messages import CallMessageIndex, call_history_message_visible
from .two_fa import TwoFAService, verify_totp


TOMBSTONE_DISPLAY = "Deleted Account"
ACCOUNT_INACTIVITY_DAYS = (30, 90, 180, 365, 548, 720)
DEFAULT_ACCOUNT_INACTIVITY_DAYS = 365
_MAX_WIRE_REVISION = (1 << 53) - 1
_HOUR_MS = 3_600_000
_DAY_MS = 24 * _HOUR_MS
_DELETION_FIELDS = (
    "users", "sessions", "devices", "push_tokens", "contacts", "conversations",
    "blocked_users", "conversation_mutes", "drafts", "history_views", "conversation_preference_versions",
    "pinned_conversations", "archived_conversations", "conversation_unread_marks", "account_settings",
    "avatar_blobs", "account_features", "contact_aliases", "contact_notes",
    "calls", "call_history", "stories", "story_source_orders", "story_read_boundaries",
    "attachments", "remote_sessions", "gif_libraries",
    "sticker_catalog", "sticker_libraries", "notification_tones", "conferences", "conference_rooms",
    "conference_media_routes", "conference_invitations", "message_send_receipts", "poll_records",
)


class AccountLifecycleService:
    def __init__(
        self,
        state: InMemoryState,
        *,
        clock: Callable[[], float] | None = None,
        two_fa_service: Optional[TwoFAService] = None,
        discard_media: Callable[[str], None] | None = None,
        discard_uploads: Callable[[str], None] | None = None,
        mutation_guard: Callable[[], AbstractContextManager[None]] | None = None,
    ) -> None:
        self._state = state
        self._clock = clock or time.time
        # Optional dependency on TwoFAService so account delete can flush
        # any pending 2FA enrollment that never confirmed (M97 leak fix).
        # Optional because legacy tests construct the service standalone.
        self._two_fa = two_fa_service
        self._discard_media = discard_media
        self._discard_uploads = discard_uploads
        self._mutation_guard = mutation_guard or state.persistence_guard

    @staticmethod
    def _inactivity_view(user_id: str, settings: dict) -> AccountInactivityResponsePayload:
        policy = settings.get("account_inactivity")
        if policy is None:
            return AccountInactivityResponsePayload(user_id, DEFAULT_ACCOUNT_INACTIVITY_DAYS, 1, False, False)
        if (not isinstance(policy, dict)
                or type(policy.get("days")) is not int or not 0 < policy["days"] <= 2_147_483_647
                or type(policy.get("revision")) is not int or not 0 < policy["revision"] <= _MAX_WIRE_REVISION):
            raise ServiceError(ErrorCode.UNKNOWN, "Could not read your account inactivity settings.")
        active_through = policy.get("active_through_ms")
        enforced = type(active_through) is int and active_through > 0 and policy["days"] in ACCOUNT_INACTIVITY_DAYS
        return AccountInactivityResponsePayload(user_id, policy["days"], policy["revision"], True, enforced)

    def get_inactivity(self, user_id: str) -> AccountInactivityResponsePayload:
        with self._state.account_settings_lock:
            if user_id not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            return self._inactivity_view(user_id, self._state.account_settings.get(user_id, {}))

    def set_inactivity(self, user_id: str, days: int, revision: int) -> AccountInactivityResponsePayload:
        if (type(days) is not int or days not in ACCOUNT_INACTIVITY_DAYS
                or type(revision) is not int or not 0 < revision < _MAX_WIRE_REVISION):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock:
            if user_id not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            current_settings = self._state.account_settings.get(user_id)
            current = self._inactivity_view(user_id, current_settings or {})
            if current.revision != revision:
                raise ServiceError(ErrorCode.ACCOUNT_INACTIVITY_CONFLICT)
            if current.expiration_enforced and current.days == days:
                return current

            policy = {"days": days, "revision": revision + 1, "active_through_ms": self._activity_hour_end()}
            updated = self._save_inactivity(user_id, current_settings, policy)
            return self._inactivity_view(user_id, updated)

    def _activity_hour_end(self) -> int:
        # Round up to bound writes while keeping a restart from shortening the period.
        return (int(self._clock() * 1000) // _HOUR_MS + 1) * _HOUR_MS

    def _save_inactivity(self, user_id: str, current_settings: dict | None, policy: dict) -> dict:
        with self._state.persistence_guard():
            updated = {**(current_settings or {}), "account_inactivity": policy}
            self._state.account_settings[user_id] = updated
            try:
                self._state.save_runtime_state()
            except Exception:
                if current_settings is None:
                    self._state.account_settings.pop(user_id, None)
                else:
                    self._state.account_settings[user_id] = current_settings
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your account inactivity settings.") from None
            return updated

    def record_activity(self, user_id: str) -> None:
        with self._state.account_settings_lock:
            settings = self._state.account_settings.get(user_id)
            policy = settings.get("account_inactivity") if settings is not None else None
            if not isinstance(policy, dict):
                return
            activity = policy.get("active_through_ms")
            if type(activity) is not int or activity <= 0:
                return
            next_activity = self._activity_hour_end()
            if next_activity > activity:
                self._save_inactivity(user_id, settings, {**policy, "active_through_ms": next_activity})

    def inactive_accounts(self) -> tuple[str, ...]:
        now_ms = int(self._clock() * 1000)
        with self._state.account_settings_lock:
            due_periods = {}
            for user_id, settings in self._state.account_settings.items():
                policy = settings.get("account_inactivity")
                if not isinstance(policy, dict) or user_id == TOMBSTONE_USER_ID:
                    continue
                days = policy.get("days")
                activity = policy.get("active_through_ms")
                if type(days) is int and days in ACCOUNT_INACTIVITY_DAYS and type(activity) is int and activity > 0:
                    deadline = activity + days * _DAY_MS
                    if deadline <= now_ms and user_id in self._state.users:
                        due_periods[user_id] = days
            if not due_periods:
                return ()

            # Login persists its session before returning. This also covers a
            # successful login that has not yet issued an authenticated request.
            active_users = set()
            for session in self._state.sessions.copy().values():
                days = due_periods.get(session.user_id)
                if days is not None and int(session.last_seen_at * 1000) + days * _DAY_MS > now_ms:
                    active_users.add(session.user_id)
            return tuple(user_id for user_id in due_periods if user_id not in active_users)

    def expire_inactive_accounts(self) -> list[tuple[list[str], dict]]:
        expired = []
        for user_id in self.inactive_accounts():
            sessions = [session.session_id for session in self._state.sessions_for_user(user_id)]
            try:
                summary = self._commit_account_removal(user_id)
            except ServiceError:
                logging.getLogger(__name__).warning("Could not persist an expired account removal.")
                continue
            expired.append((sessions, summary))
        return expired

    # ---- export ----

    def export(self, user_id: str) -> dict:
        return self.archive_metadata(user_id, include_authored_messages=True)

    def _authored_messages_locked(self, user_id: str) -> list[dict]:
        authored_messages: list[dict] = []
        for conv in self._state.conversations.copy().values():
            if user_id not in conv.participant_user_ids:
                continue
            history = self._state.history_views.get((user_id, conv.conversation_id))
            hidden = history.hidden_message_ids if history is not None else ()
            for msg in conv.messages:
                if (msg.get("sender_user_id") == user_id and not msg.get("deleted")
                        and not msg.get("scheduled") and msg.get("message_id") not in hidden):
                    entry = {
                        "conversation_id": conv.conversation_id,
                        "message_id": msg.get("message_id"),
                        "text": msg.get("text", ""),
                        "created_at_ms": msg.get("created_at_ms"),
                        "attachment_id": msg.get("attachment_id", ""),
                    }
                    action = pin_action_payload(msg.get("pin_action"))
                    if action is not None:
                        entry["pin_action"] = asdict(action)
                    authored_messages.append(entry)
        return authored_messages

    def archive_metadata(self, user_id: str, *, include_authored_messages: bool = False) -> dict:
        user = self._state.users.get(user_id)
        if user is None:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        profile = {
            "user_id": user.user_id,
            "username": user.public_username,
            "email": user.email,
            "display_name": user.display_name,
            "bio": user.bio,
            "avatar_attachment_id": user.avatar_attachment_id,
            "two_fa_enabled": bool(user.two_fa_secret),
        }
        if user.first_name is not None:
            profile["first_name"] = user.first_name
            profile["last_name"] = user.last_name
        devices = [
            asdict(d) for d in self._state.devices.copy().values() if d.user_id == user_id
        ]
        sessions = [
            {
                "device_id": s.device_id,
                "last_seen_at": s.last_seen_at,
            }
            for s in self._state.sessions.copy().values()
            if s.user_id == user_id
        ]
        with self._state.contacts_lock:
            contact_notes = self._state.contact_notes.get(user_id, {})
            contacts = [
                {"target_user_id": target, **({"note": contact_notes[target]} if target in contact_notes else {})}
                for target in self._state.contacts.get(user_id, [])
            ]
        # Registration metadata is useful in an archive. Live delivery
        # credentials and session identifiers must stay with the service.
        push_tokens = [
            {"device_id": t.device_id, "platform": t.platform, "registered_at_ms": t.registered_at_ms}
            for t in self._state.push_tokens if t.user_id == user_id
        ]
        with self._state.calls_lock, self._state.persistence_guard():
            message_index: CallMessageIndex = {}
            conferences = [
                {key: value for key, value in asdict(record).items() if key not in {"link_hash", "start_key_hash"}}
                for record in self._state.conferences.values()
                if user_id == record.owner_user_id or user_id in record.invited_user_ids
            ]
            call_history = [
                {key: value for key, value in asdict(call).items() if key != "hidden_for_user_ids"}
                for call in self._state.call_history.values()
                if user_id in (call.caller_user_id, call.callee_user_id) and user_id not in call.hidden_for_user_ids
                and call_history_message_visible(self._state, call, user_id, message_index)
            ]
            authored_messages = self._authored_messages_locked(user_id) if include_authored_messages else []
            private_pins = [
                {"conversation_id": conversation.conversation_id, "message_id": message["message_id"]}
                for conversation in self._state.conversations.values()
                if user_id in conversation.participant_user_ids and is_private_pin_peer(conversation)
                for message in conversation.messages
                if not message.get("scheduled")
                and message.get("message_id") not in getattr(
                    self._state.history_views.get((user_id, conversation.conversation_id)), "hidden_message_ids", (),
                )
                and pinned_for_viewer(conversation, message, user_id)
            ]
        with self._state.account_settings_lock:
            reaction_settings = deepcopy(self._state.account_settings.get(user_id, {}).get(
                "reaction_notification_settings", {}))
            notification_tones = [tone.descriptor() for tone in self._state.notification_tones.values()
                                  if tone.user_id == user_id]
            template_media = quick_reply_media_metadata(self._state.account_features.get(user_id, {}))
        with self._state.gif_libraries_lock:
            library = self._state.gif_libraries.get(user_id)
            saved_gifs = [
                {"id": item.gif_id, "filename": item.filename, "mime_type": item.mime_type,
                 "size_bytes": item.size_bytes, "document_media": deepcopy(item.document_media),
                 "caption": item.caption, "saved_at_ms": item.saved_at_ms, "sha256": item.sha256}
                for item in library.items
            ] if library else []
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            library = self._state.sticker_libraries.get(user_id)
            catalog = self._state.sticker_catalog
            features = self._state.account_features.get(user_id, {})
            if features.get(BUSINESS_BOTS_FEATURE):
                profile[BUSINESS_BOTS_FEATURE] = {
                    **deepcopy(features[BUSINESS_BOTS_FEATURE]), "execution_available": False,
                }
            if features.get(BUSINESS_BOT_RUNTIME_FEATURE):
                profile[BUSINESS_BOT_RUNTIME_FEATURE] = deepcopy(features[BUSINESS_BOT_RUNTIME_FEATURE])
            if features.get(BUSINESS_BOT_CHATS_FEATURE):
                profile[BUSINESS_BOT_CHATS_FEATURE] = deepcopy(features[BUSINESS_BOT_CHATS_FEATURE])
            if features.get("emoji_status_collectibles"):
                profile["emoji_status_collectibles"] = deepcopy(features["emoji_status_collectibles"])
            if status_sticker_ids(features):
                profile["emoji_status"] = {
                    "current": deepcopy(features.get("emoji_status_v2", {})),
                    "recent_document_ids": status_recent_sticker_ids(features),
                    "recent_statuses": deepcopy(features.get("emoji_status_recent_typed", [])),
                }
            installed_ids = list(library.installed_set_ids) if library else []
            published_ids = [key for key, pack in catalog.sets.items() if pack.owner_user_id == user_id]
            set_ids = list(dict.fromkeys([*installed_ids, *published_ids]))
            packs = [catalog.sets[key] for key in set_ids if key in catalog.sets]
            favorite_ids = list(library.favorite_ids) if library else []
            recent_ids = list(library.recent_ids) if library else []
            asset_ids = list(dict.fromkeys([
                *favorite_ids, *recent_ids,
                *(identifier for pack in packs for identifier in pack.sticker_ids),
                *sorted(account_sticker_ids(features)),
            ]))
            sticker_library = {
                "revision": library.revision if library else 1,
                "favorite_ids": favorite_ids,
                "recent_ids": recent_ids,
                "installed_set_ids": installed_ids,
                "published_set_ids": published_ids,
                "sets": [
                    {"id": pack.set_id, "title": pack.title, "short_name": pack.short_name,
                     "sticker_ids": list(pack.sticker_ids)}
                    for pack in packs
                ],
                "assets": [
                    {"id": asset.sticker_id, "filename": asset.filename, "mime_type": asset.mime_type,
                     "size_bytes": asset.size_bytes, "document_media": deepcopy(asset.document_media),
                     "sha256": asset.sha256}
                    for identifier in asset_ids if (asset := catalog.assets.get(identifier)) is not None
                ],
            }
        return {
            "exported_at_ms": int(self._clock() * 1000),
            **({"authored_messages": authored_messages} if include_authored_messages else {}),
            **({"private_message_pins": private_pins} if private_pins else {}),
            **({"notification_tones": notification_tones} if notification_tones else {}),
            **({"reaction_notification_settings": reaction_settings} if reaction_settings else {}),
            "user_id": user_id,
            "profile": profile,
            "devices": devices,
            "sessions": sessions,
            "contacts": contacts,
            "push_tokens": push_tokens,
            "call_history": call_history,
            "conferences": conferences,
            "saved_gifs": saved_gifs,
            "sticker_library": sticker_library,
            "quick_reply_media": template_media,
        }

    # ---- delete ----

    def delete(self, user_id: str, *, password: str, two_fa_code: str = "") -> dict:
        user = self._state.users.get(user_id)
        if user is None:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        # Confirm password (constant-time via verify_password's hmac.compare_digest).
        if not password or not verify_password(password, user.password_hash):
            raise ServiceError(ErrorCode.ACCOUNT_DELETE_AUTH_FAILED)
        if user.two_fa_secret:
            if not two_fa_code or not verify_totp(user.two_fa_secret, two_fa_code,
                                                  at=self._clock()):
                raise ServiceError(ErrorCode.ACCOUNT_DELETE_AUTH_FAILED)

        return self._commit_account_removal(user_id)

    def _commit_account_removal(self, user_id: str) -> dict:
        with (self._state.stories_lock, self._state.calls_lock, self._state.gif_libraries_lock,
              self._state.sticker_libraries_lock, self._mutation_guard()):
            staged = copy(self._state)
            vars(staged).update(deepcopy({name: getattr(self._state, name) for name in _DELETION_FIELDS}))
            summary, orphaned_media = self._remove_account(staged, user_id)
            try:
                staged.save_runtime_state()
            except Exception:
                raise ServiceError(ErrorCode.UNKNOWN, "Could not delete your account. Try again.") from None
            vars(self._state).update({name: getattr(staged, name) for name in _DELETION_FIELDS})

        if self._two_fa is not None:
            self._two_fa.discard_pending_enrollment(user_id)
        if self._discard_uploads is not None:
            self._discard_uploads(user_id)
        if self._discard_media:
            for key in orphaned_media:
                try:
                    self._discard_media(key)
                except OSError:
                    logging.getLogger(__name__).warning("Could not remove a detached account media blob.")
        return summary

    @staticmethod
    def _call_removal_notifications(
        state: InMemoryState, user_id: str,
    ) -> tuple[list[tuple[CallStatePayload, dict[str, str]]], dict[str, list[str]]]:
        terminated: list[tuple[CallStatePayload, dict[str, str]]] = []
        history_changes: dict[str, list[str]] = {}
        for call in state.calls.values():
            if user_id not in (call.caller_user_id, call.callee_user_id) or call.state not in ("ringing", "accepted"):
                continue
            payload = CallStatePayload(
                call_id=call.call_id, caller_user_id=call.caller_user_id,
                caller_device_id=call.caller_device_id, callee_user_id=call.callee_user_id,
                callee_device_id=call.callee_device_id, kind=call.kind,
                state="ended" if call.state == "accepted" else "canceled",
                detail="participant_account_removed",
                request_id=call.request_id,
            )
            devices = {
                call.caller_user_id: call.caller_device_id,
                call.callee_user_id: "" if call.ring_all_devices else call.callee_device_id,
            }
            terminated.append((payload, devices))
        for call in state.call_history.values():
            participants = (call.caller_user_id, call.callee_user_id)
            if user_id not in participants:
                continue
            for viewer in participants:
                if viewer != user_id and viewer not in call.hidden_for_user_ids:
                    history_changes.setdefault(viewer, []).append(call.call_id)
        return terminated, history_changes

    @staticmethod
    def _remove_account(state: InMemoryState, user_id: str) -> tuple[dict, list[str]]:
        terminated_calls, call_history_changes = AccountLifecycleService._call_removal_notifications(state, user_id)
        call_owner_sessions = {
            call.call_id: {session for session in (call.caller_session_id, call.callee_session_id) if session}
            for call in state.calls.values()
            if user_id in (call.caller_user_id, call.callee_user_id) and call.state in ("ringing", "accepted")
        }
        canceled_conference_invitations = []
        for invitation_id, invitation in list(state.conference_invitations.items()):
            if user_id in (invitation.caller_user_id, invitation.callee_user_id):
                if invitation.state == "ringing":
                    canceled_conference_invitations.append({
                        **ConferenceInvitationService.view(invitation),
                        "state": "canceled", "detail": "participant_account_removed",
                    })
                state.conference_invitations.pop(invitation_id)
        for record in state.poll_records.values():
            if record.creator_user_id == user_id:
                record.creator_user_id = TOMBSTONE_USER_ID

        sessions_revoked = 0
        for sid in list(state.sessions):
            if state.sessions[sid].user_id == user_id:
                del state.sessions[sid]
                sessions_revoked += 1

        devices_removed = 0
        for did in list(state.devices):
            if state.devices[did].user_id == user_id:
                del state.devices[did]
                devices_removed += 1

        push_tokens_removed_before = len(state.push_tokens)
        state.push_tokens = [
            t for t in state.push_tokens if t.user_id != user_id
        ]
        push_tokens_removed = push_tokens_removed_before - len(state.push_tokens)

        # Contacts: remove user_id as owner, and remove user_id from
        # everyone else's lists too so they don't reference a dead user.
        contacts_removed = 0
        if user_id in state.contacts:
            contacts_removed += len(state.contacts.pop(user_id, []))
        for owner_id, target_list in state.contacts.items():
            new_list = [t for t in target_list if t != user_id]
            if len(new_list) != len(target_list):
                contacts_removed += len(target_list) - len(new_list)
                state.contacts[owner_id] = new_list

        # Messages: tombstone authorship instead of deleting. This matches
        # Telegram's behavior (other peers keep their conversation history;
        # the deleted account just shows up as "Deleted Account").
        messages_tombstoned = 0
        affected_conversations = []
        for conv in state.conversations.values():
            primary_ids = [identifier for identifier, link in conv.invite_links.items()
                           if link.creator_user_id == user_id and link.permanent_token]
            for identifier in primary_ids:
                del conv.invite_links[identifier]
            changed = conv.join_requests.pop(user_id, None) is not None
            changed = bool(primary_ids) or changed
            if conv.roles.pop(user_id, None) is not None:
                changed = True
            if conv.read_markers.pop(user_id, None) is not None:
                changed = True
            # Replace participant references too — the deleted user shouldn't
            # remain in the participant list.
            if user_id in conv.participant_user_ids:
                remaining = [peer for peer in conv.participant_user_ids if peer != user_id]
                if conv.effective_peer_kind == "user" and remaining and TOMBSTONE_USER_ID not in remaining:
                    remaining.append(TOMBSTONE_USER_ID)
                    conv.title = TOMBSTONE_DISPLAY
                conv.participant_user_ids = remaining
                changed = True
            tags = conv.group_policy.get("member_tags", {})
            if user_id in tags:
                conv.group_policy = {**conv.group_policy, "tag_revision": conv.group_policy["tag_revision"] + 1,
                    "member_tags": {peer: tag for peer, tag in tags.items() if peer != user_id}}
                changed = True
            retained_messages = []
            for msg in conv.messages:
                for key in ("mention_user_ids", "mention_read_user_ids"):
                    identifiers = msg.get(key)
                    if isinstance(identifiers, list) and user_id in identifiers:
                        msg = {**msg, key: [peer for peer in identifiers if peer != user_id]}
                        changed = True
                readers = msg.get("media_read_user_ids")
                if isinstance(readers, list) and user_id in readers:
                    msg = {**msg, "media_read_user_ids": [peer for peer in readers if peer != user_id]}
                    changed = True
                before_pin_cleanup = msg
                msg = erase_private_pin_owner(conv, msg, user_id)
                changed = changed or msg is not before_pin_cleanup
                if msg.get("sender_user_id") != user_id:
                    records = msg.get(ACTIVITY_KEY)
                    if isinstance(records, list):
                        retained = [item for item in records
                                    if not isinstance(item, dict) or item.get("actor_user_id") != user_id]
                        if len(retained) != len(records):
                            msg = dict(msg)
                            if retained:
                                msg[ACTIVITY_KEY] = retained
                            else:
                                msg.pop(ACTIVITY_KEY, None)
                            changed = True
                    retained_messages.append(msg)
                    continue
                changed = True
                if msg.get("scheduled"):
                    continue
                retained_messages.append({
                    "message_id": msg["message_id"],
                    "sender_user_id": TOMBSTONE_USER_ID,
                    "created_at_ms": int(msg.get("created_at_ms", 0)),
                    "text": "",
                    "deleted": True,
                })
                messages_tombstoned += 1
            if changed:
                # Membership and message tombstones commit together. Older
                # viewers need a fresh authoritative snapshot of this chat.
                conv.messages = retained_messages
                conv.change_seq += 1
                conv.changes.clear()
                affected_conversations.append(conv.conversation_id)

        orphaned_media = []
        for tone_id, tone in list(state.notification_tones.items()):
            if tone.user_id == user_id:
                state.notification_tones.pop(tone_id)
                orphaned_media.append(tone.storage_key)
        library = state.gif_libraries.pop(user_id, None)
        if library:
            orphaned_media.extend(item.storage_key for item in library.items if item.storage_key)
        state.sticker_libraries.pop(user_id, None)
        for pack in state.sticker_catalog.sets.values():
            if pack.owner_user_id == user_id:
                pack.owner_user_id = TOMBSTONE_USER_ID
        orphaned_media.extend(prune_sticker_assets(
            state.sticker_catalog, state.sticker_libraries,
            (features for owner, features in state.account_features.items() if owner != user_id),
        ))
        visible_attachments = {
            key for conversation in state.conversations.values() for row in conversation.messages
            if not row.get("deleted") for key in message_attachment_ids(row)
        }
        for attachment_id, attachment in list(state.attachments.items()):
            if attachment.uploader_user_id != user_id:
                continue
            if attachment_id in visible_attachments:
                attachment.uploader_user_id = ""
            else:
                state.attachments.pop(attachment_id)
                orphaned_media.append(attachment.storage_key)

        # Finally drop the user record itself.
        state.blocked_users.pop(user_id, None)
        for owner, entries in list(state.blocked_users.items()):
            remaining = [entry for entry in entries if entry.target_user_id != user_id]
            if remaining:
                state.blocked_users[owner] = remaining
            else:
                state.blocked_users.pop(owner)
        for key in list(state.conversation_mutes):
            if key[0] == user_id:
                state.conversation_mutes.pop(key, None)

        for key in list(state.message_send_receipts):
            if key[0] == user_id:
                state.message_send_receipts.pop(key, None)
        for key in list(state.drafts):
            if key[0] == user_id:
                state.drafts.pop(key, None)
        for key in list(state.history_views):
            if key[0] == user_id:
                state.history_views.pop(key, None)
        for key in list(state.conversation_preference_versions):
            if key[0] == user_id:
                state.conversation_preference_versions.pop(key, None)
        state.pinned_conversations.pop(user_id, None)
        state.archived_conversations.pop(user_id, None)
        state.conversation_unread_marks.pop(user_id, None)

        state.account_settings.pop(user_id, None)
        for photo_id, photo in list(state.avatar_blobs.items()):
            if photo.user_id == user_id and not photo.conversation_id:
                state.avatar_blobs.pop(photo_id, None)
        for settings in state.account_settings.values():
            voices = settings.get("voice_privacy")
            if voices and (user_id in voices["always"] or user_id in voices["never"]):
                settings["voice_privacy"] = {
                    **voices, "always": [peer for peer in voices["always"] if peer != user_id],
                    "never": [peer for peer in voices["never"] if peer != user_id],
                    "revision": voices["revision"] + 1,
                }
            for name in ("birthday", "presence_privacy", "call_privacy", "forward_privacy",
                         "profile_photo_privacy", "profile_bio_privacy"):
                rule = settings.get(name)
                if rule and any(user_id in rule[key] for key in ("always", "never")):
                    settings[name] = {**rule, "revision": rule["revision"] + 1,
                        **{key: [peer for peer in rule[key] if peer != user_id] for key in ("always", "never")}}
            for key in ("group_invite_always_allow_user_ids", "group_invite_never_allow_user_ids"):
                if user_id in settings.get(key, ()):
                    settings[key] = [entry for entry in settings[key] if entry != user_id]
        features = state.account_features.pop(user_id, {})
        deleted_bot = features.get(BUSINESS_BOTS_FEATURE, {}).get("configuration", {}).get("bot_id", "")
        business_bot_connections_changed = [(user_id, deleted_bot)] if deleted_bot else []
        orphaned_media.extend(
            asset["storage_key"] for asset in features.get(MEDIA_FEATURE, {}).values()
            if asset.get("storage_key")
        )
        business_bot_owners = []
        private_conversations = {identifier for identifier, conversation in state.conversations.items()
                                 if conversation.effective_peer_kind == "user"
                                 and len(conversation.participant_user_ids) == 2
                                 and TOMBSTONE_USER_ID not in conversation.participant_user_ids}
        for owner, features in state.account_features.items():
            configuration = deepcopy(features.get(BUSINESS_BOTS_FEATURE))
            pauses = deepcopy(features.get(BUSINESS_BOT_CHATS_FEATURE))
            runtime = deepcopy(features.get(BUSINESS_BOT_RUNTIME_FEATURE))
            remove_business_bot_references(features, user_id, conversation_ids=private_conversations)
            if (configuration != features.get(BUSINESS_BOTS_FEATURE)
                    or pauses != features.get(BUSINESS_BOT_CHATS_FEATURE)
                    or runtime != features.get(BUSINESS_BOT_RUNTIME_FEATURE)):
                business_bot_owners.append(owner)
                previous_bot = configuration.get("configuration", {}).get("bot_id", "") if configuration else ""
                current_bot = features.get(BUSINESS_BOTS_FEATURE, {}).get("configuration", {}).get("bot_id", "")
                for bot in {previous_bot, current_bot}:
                    if bot:
                        business_bot_connections_changed.append((owner, bot))
            for config in features.get("business_automation", {}).values():
                rule = config["rule"]
                if any(user_id in rule[key] for key in ("include_users", "exclude_users")):
                    for key in ("include_users", "exclude_users"):
                        rule[key] = [peer for peer in rule[key] if peer != user_id]
                    config["revision"] += 1
        state.contact_aliases.pop(user_id, None)
        for aliases in state.contact_aliases.values():
            aliases.pop(user_id, None)
        state.contact_notes.pop(user_id, None)
        for notes in state.contact_notes.values():
            notes.pop(user_id, None)

        state.users.pop(user_id, None)
        for remote_id, remote in list(state.remote_sessions.items()):
            if user_id in (remote.requester_user_id, remote.target_user_id):
                state.remote_sessions.pop(remote_id)
        for conference_id, record in list(state.conferences.items()):
            room = state.conference_rooms.get(conference_id)
            if record.owner_user_id == user_id:
                state.conferences.pop(conference_id)
                state.conference_rooms.pop(conference_id, None)
            else:
                state.conferences[conference_id] = replace(
                    record, invited_user_ids=[peer for peer in record.invited_user_ids if peer != user_id],
                )
                if room is not None:
                    room.members.pop(user_id, None)
        for route_id, route in list(state.conference_media_routes.items()):
            if (route.conference_id not in state.conferences
                    or user_id in (route.first.user_id, route.second.user_id)):
                state.conference_media_routes.pop(route_id)
                room = state.conference_rooms.get(route.conference_id)
                if room is not None:
                    room.routes = {pair: value for pair, value in room.routes.items() if value != route_id}
        for records in (state.calls, state.call_history):
            for call_id, call in list(records.items()):
                if user_id in (call.caller_user_id, call.callee_user_id):
                    records.pop(call_id)
        state.story_source_orders.pop(user_id, None)
        state.story_read_boundaries = {
            key: order for key, order in state.story_read_boundaries.items() if user_id not in key
        }
        for story_id, story in list(state.stories.items()):
            if story.owner_user_id == user_id:
                del state.stories[story_id]
                orphaned_media.append(story.storage_key)
            elif user_id in story.views or user_id in story.allowed_user_ids or user_id in story.likes:
                state.stories[story_id] = replace(story,
                    views={viewer: viewed for viewer, viewed in story.views.items() if viewer != user_id},
                    likes={viewer: liked for viewer, liked in story.likes.items() if viewer != user_id},
                    allowed_user_ids=[viewer for viewer in story.allowed_user_ids if viewer != user_id],
                )

        return {
            "user_id": user_id,
            "sessions_revoked": sessions_revoked,
            "devices_removed": devices_removed,
            "push_tokens_removed": push_tokens_removed,
            "messages_tombstoned": messages_tombstoned,
            "contacts_removed": contacts_removed,
            "affected_conversations": affected_conversations,
            "business_bot_owners": business_bot_owners,
            "business_bot_connections_changed": business_bot_connections_changed,
            "terminated_calls": terminated_calls,
            "call_owner_sessions": call_owner_sessions,
            "call_history_changes": call_history_changes,
            "canceled_conference_invitations": canceled_conference_invitations,
        }, orphaned_media

    def describe(self) -> str:
        return "account lifecycle service — GDPR-style export + tombstoning delete"
