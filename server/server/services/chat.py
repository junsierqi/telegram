from __future__ import annotations

import base64
import binascii
import heapq
import json
import logging
from copy import deepcopy
from dataclasses import asdict, replace
import hashlib
import re
import secrets
import threading
import time
from collections.abc import Iterable, Iterator
from contextlib import AbstractContextManager, ExitStack, contextmanager, nullcontext
from typing import Callable

from ..business_bot_runtime import retained_bot_message_ids, stored_bot_author
from ..contact_cards import ContactCardIntent
from ..pin_actions import pin_action_payload, reject_pin_action_mutation
from ..message_pins import (
    PIN_OWNER_KEY, apply_pin_update, is_private_pin_peer, pin_update, pinned_for_viewer,
    private_pin_change_visible, pinned_messages_page,
)
from ..conference import discard_conference_rooms, stage_conversation_calls_end
from ..media_read import (
    MEDIA_READ_USERS, initialize_media_read, media_read_recipients, media_unread,
)
from ..message_mentions import (
    MENTION_READ_USERS, conversation_mentions, initialize_mentions, mention_status,
)
from ..poll_records import poll_message_references, poll_record_for_message
from ..protocol import (
    MessageMediaReadUpdatePayload,
    AttachmentFetchResponsePayload,
    AttachmentFetchChunkResponsePayload,
    MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES,
    ChannelLookupResponsePayload,
    ChecklistDescriptor,
    ChecklistTask,
    ContactCardPayload,
    ContactVcardPayload,
    ConversationChangeDescriptor,
    ConversationDescriptor,
    ConversationUnreadStatePayload,
    ConversationPreferencesStatePayload,
    ConversationPreferencesChangedPayload,
    ErrorCode,
    GroupPolicyPayload,
    GroupMemberTagsRequestPayload,
    InviteLinkCreateResponsePayload,
    InviteLinkSourceResponsePayload,
    InviteLinkPrimaryResponsePayload,
    InviteLinkDescriptor,
    InviteLinkListResponsePayload,
    InviteLinkRedeemResponsePayload,
    JoinRequestDescriptor,
    JoinRequestListResponsePayload,
    MessageDeletedPayload,
    MessagesDeletedPayload,
    MessageDeleteBatchResponsePayload,
    MessageDeliverPayload,
    MessageTextPreflightRequestPayload,
    MessagePhotoPreflightRequestPayload,
    MessageDescriptor,
    MessageEditedPayload,
    MessagePinUpdatedPayload,
    MessagePinsRequestPayload,
    MessagePinsResponsePayload,
    MessagePinsClearResponsePayload,
    PinMessageActionPayload,
    MessageSearchResultDescriptor,
    ScheduledMessagesResponsePayload,
    SavedMessagesHistoryUpdatedPayload,
    SavedMessageGroupDescriptor,
    SavedMessageGroupsResponsePayload,
    SavedMessageGroupHistoryResponsePayload,
    MessageReadUpdatePayload,
    MessageReactionUpdatedPayload,
    PersonalChannelDescriptor,
    PersonalChannelResponsePayload,
    ServiceError,
    SharedMediaEntryDescriptor,
    conversation_scope_ids,
)
from ..message_sends import (
    MEDIA_GROUP_MAX_ITEMS, new_media_group_id, optional_media_group_id, photo_group_sizes,
    MessageSendReceipt,
    forward_intent_fingerprint,
    intent_fingerprint,
    media_intent_fingerprint,
    send_intent_fingerprint,
    validate_clear_draft,
    validate_send_request_id,
    validate_schedule_repeat_period,
)
from ..notification_activity import (
    ACTIVITY_KEY, activity_records, record_poll_vote, record_reaction, replace_activity,
)
from ..state import (
    AttachmentRecord, AvatarBlobRecord, CallHistoryRecord, ConversationHistoryView, ConversationRecord,
    DraftRecord, InMemoryState, InviteLinkRecord, JoinRequestRecord, TOMBSTONE_USER_ID,
)
from .attachment_store import AttachmentBlobStore, message_attachment_ids, poll_attachment_ids
from .archive import ArchiveService
from .conversation_preferences import (
    advance_preference_version, preference_snapshot, preference_version, restore_preference_version,
)
from .document_media import validate_document_media
from .image_metadata import validate_photo_contents, validate_photo_metadata
from .attachment_uploads import (
    AttachmentUploads, BufferedUpload, DEFAULT_CHUNK_SIZE_BYTES, MAX_ACTIVE_UPLOADS_PER_USER,
    MAX_ACTIVE_UPLOADS_TOTAL, MAX_CHUNKED_UPLOAD_BYTES, UPLOAD_IDLE_TIMEOUT_SECONDS,
)
from .rich_text import message_formatting
from .voice_privacy import VoicePrivacyService
from .business_automation import BusinessAutomationService
from .people_privacy import PeoplePrivacy
from .saved_messages import (
    SavedMessageGroupRecords, invalid_saved_page, saved_group_history_page, saved_group_page,
    saved_message_groups, saved_page_limit,
)
from .message_privacy import MessagePrivacy
from .notification_activity import NotificationActivityService
from .message_deletion_receipts import MessageDeletionReceipts
from .call_messages import CallMessageIndex, call_message_participant, call_message_payload, linked_call_message
from .polls import PollsService
from .group_policy import (
    DEFAULT_GROUP_PERMISSIONS, GROUP_MEDIA_PERMISSIONS_VERSION, GROUP_SLOW_MODE_INTERVALS, SUPPORTED_GROUP_PERMISSIONS,
    GroupPermission, attachment_permission,
)

MAX_ATTACHMENT_SIZE_BYTES = 1_048_576  # 1 MB
MAX_AVATAR_SIZE_BYTES = 2 * 1_048_576
MAX_CONVERSATION_CHANGES = 512
PRIVATE_READ_TIME_WINDOW_MS = 7 * 24 * 60 * 60 * 1000
CHANNEL_USERNAME_PATTERN = re.compile(r"[a-z][a-z0-9_]{4,31}", re.ASCII)
INVITE_TOKEN_PATTERN = re.compile(r"iv1_[A-Za-z0-9_-]{32}", re.ASCII)


class _UploadSession(BufferedUpload):
    """Per-upload state held in memory while the client streams chunks.

    Stored in the shared byte registry, never persisted. After a process
    restart the client starts another buffer with its original operation key.
    """
    __slots__ = (
        "conversation_id", "filename", "mime_type", "options", "draft_to_clear",
    )

    def __init__(self, user_id: str, conversation_id: str,
                 filename: str, mime_type: str, total_size_bytes: int, options: dict | None = None,
                 draft_before_send: DraftRecord | None = None, request_id: str = "") -> None:
        super().__init__(user_id, request_id, "chat", total_size_bytes)
        self.conversation_id = conversation_id
        self.filename = filename
        self.mime_type = mime_type
        self.options = deepcopy(options or {})
        self.draft_to_clear = draft_before_send if self.options.get("clear_draft", False) else None


class _PhotoAlbumUpload(BufferedUpload):
    __slots__ = ("conversation_id", "parts", "options", "media_album")

    def __init__(self, actor: str, conversation_id: str, request_id: str,
                 parts: list[dict], options: dict, *, media_album: bool = False) -> None:
        purpose = "chat_media_album" if media_album else "chat_photo_album"
        super().__init__(actor, request_id, purpose, sum(part["size_bytes"] for part in parts))
        self.conversation_id = conversation_id
        self.parts = deepcopy(parts)
        self.options = deepcopy(options)
        self.media_album = media_album


class ChatService:
    def __init__(
        self,
        state: InMemoryState,
        attachment_store: AttachmentBlobStore | None = None,
        *,
        archive_service: ArchiveService | None = None,
        voice_privacy: VoicePrivacyService | None = None,
        business_automation: BusinessAutomationService | None = None,
        is_online: Callable[[str], bool] | None = None,
        on_business_reply: Callable[[MessageDeliverPayload], None] | None = None,
        on_preference_change: Callable[[str, ConversationPreferencesChangedPayload], None]
        | None = None,
        on_scheduled_delivery: Callable[[MessageDeliverPayload], None] | None = None,
        on_auto_delete: Callable[[MessageDeletedPayload], None] | None = None,
        on_history_reopened: Callable[[str, ConversationDescriptor], None] | None = None,
        on_call_message_deleted: Callable[[str, MessageDeletedPayload], None] | None = None,
        notification_activity: NotificationActivityService | None = None,
        on_scheduled_queue_change: Callable[[str, str], None] | None = None,
        uploads: AttachmentUploads | None = None,
        stage_business_bot_messages: Callable[
            [ConversationRecord, list[dict]], AbstractContextManager[None]] | None = None,
        stage_business_bot_message_edit: Callable[
            [ConversationRecord, dict, dict], AbstractContextManager[None]] | None = None,
        stage_business_bot_message_deletions: Callable[
            [ConversationRecord, list[dict], str, bool], AbstractContextManager[None]] | None = None,
    ) -> None:
        self._state = state
        self._attachment_store = attachment_store or AttachmentBlobStore(None)
        self._archive_service = archive_service
        self._voice_privacy = voice_privacy or VoicePrivacyService(state)
        self._business_automation = business_automation
        self._stage_business_bot_messages = stage_business_bot_messages
        self._stage_business_bot_message_edit = stage_business_bot_message_edit
        self._stage_business_bot_message_deletions = stage_business_bot_message_deletions
        self.forward_privacy = PeoplePrivacy(
            state,
            "forward_privacy",
            ErrorCode.FORWARD_PRIVACY_CONFLICT,
            "forwarded message privacy",
        )
        self.profile_photo_privacy = PeoplePrivacy(
            state,
            "profile_photo_privacy",
            ErrorCode.PROFILE_PHOTO_PRIVACY_CONFLICT,
            "profile photo privacy",
            default_audience="nobody",
        )
        self.profile_bio_privacy = PeoplePrivacy(
            state,
            "profile_bio_privacy",
            ErrorCode.PROFILE_BIO_PRIVACY_CONFLICT,
            "profile bio privacy",
            default_audience="nobody",
        )
        self.message_privacy = MessagePrivacy(state)
        self._is_online = is_online or (lambda _: False)
        self._on_business_reply = on_business_reply
        self._on_preference_change = on_preference_change
        self._on_scheduled_delivery = on_scheduled_delivery
        self._on_scheduled_queue_change = on_scheduled_queue_change
        self._on_auto_delete = on_auto_delete
        self._on_history_reopened = on_history_reopened
        self._on_call_message_deleted = on_call_message_deleted
        self._message_counter = self._next_message_counter()
        self._message_commit_sequence = 0
        self.uploads = uploads or AttachmentUploads()
        self._uploads = self.uploads.sessions
        self._membership_lock = threading.RLock()
        self._delivery_lock = threading.RLock()
        self._deletion_receipts = MessageDeletionReceipts(state)
        self.notification_activity = notification_activity or NotificationActivityService(state)
        self._schedule_revision = 0
        self._scheduled = [
            (
                int(message.get("scheduled_at_ms", 0) or 0),
                conversation.conversation_id,
                message["message_id"],
            )
            for conversation in self._state.conversations.values()
            for message in conversation.messages
            if message.get("scheduled") and not message.get("deleted")
        ]
        heapq.heapify(self._scheduled)
        self._expiry = [
            (int(message["expires_at_ms"]), conversation.conversation_id, message["message_id"])
            for conversation in self._state.conversations.values()
            for message in conversation.messages
            if message.get("expires_at_ms") and not message.get("deleted")
        ]
        heapq.heapify(self._expiry)

    @contextmanager
    def conversation_membership_guard(self) -> Iterator[None]:
        # Call services acquire calls_lock first, as call_history_mutation does.
        with self._membership_lock, self._delivery_lock:
            yield

    @contextmanager
    def message_mutation(self) -> Iterator[None]:
        # Signaling may own calls_lock before entering here. Chat paths never
        # acquire calls_lock after these locks, avoiding an inverted order.
        # Nested archive work reads contact policy as well as preferences. Take
        # these domains before persistence, matching their ordinary mutations.
        with (self._membership_lock, self._delivery_lock,
              self._state.conversation_preferences_lock, self._state.contacts_lock,
              self._state.account_settings_lock, self._state.persistence_guard()):
            yield

    @contextmanager
    def call_history_mutation(self) -> Iterator[None]:
        with self.message_mutation():
            yield

    def record_call_result(
        self, record: CallHistoryRecord,
    ) -> tuple[CallHistoryRecord, MessageDeliverPayload]:
        action = call_message_payload({
            "call_id": record.call_id, "kind": record.kind, "outcome": record.outcome,
            "duration_ms": record.ended_at_ms - record.accepted_at_ms
            if record.outcome == "ended" else 0,
        })
        if action is None:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid completed call result.")
        with self.call_history_mutation():
            participants = [record.caller_user_id, record.callee_user_id]
            if len(set(participants)) != 2 or any(user not in self._state.users for user in participants):
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            previous = self._state.call_history.get(record.call_id)
            if previous is not None:
                linked = linked_call_message(self._state, previous)
                if (linked is None or replace(previous, conversation_id="", message_id="", message_version=0)
                        != replace(record, conversation_id="", message_id="", message_version=0)):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "This call result already exists.")
                conversation, message = linked
                return previous, MessageDeliverPayload(
                    conversation.conversation_id, message["message_id"], message["sender_user_id"],
                    message["text"], created_at_ms=message["created_at_ms"], call_action=action,
                )
            conversation = min((item for item in self._state.conversations.values()
                                if item.effective_peer_kind == "user"
                                and set(item.participant_user_ids) == set(participants)),
                               key=lambda item: item.conversation_id, default=None)
            created = conversation is None
            if created:
                conversation = ConversationRecord(
                    conversation_id="conv_chat_" + secrets.token_hex(16),
                    participant_user_ids=participants, peer_kind="user",
                    auto_delete_seconds=self._default_auto_delete(record.caller_user_id),
                )
                self._state.conversations[conversation.conversation_id] = conversation
            now = record.ended_at_ms
            message = {
                "message_id": self._allocate_message_id(conversation),
                "sender_user_id": record.caller_user_id,
                "text": "Video call" if record.kind == "video" else "Voice call",
                "created_at_ms": now, "call_action": asdict(action),
            }
            if conversation.auto_delete_seconds:
                message["expires_at_ms"] = now + conversation.auto_delete_seconds * 1000
            linked_record = replace(record, conversation_id=conversation.conversation_id,
                                    message_id=message["message_id"])
            count, sequence = len(conversation.messages), conversation.change_seq
            changes = list(conversation.changes)
            preferences = (self._archive_service.incoming_message(
                conversation, record.caller_user_id,
                first=not any(not item.get("scheduled") for item in conversation.messages), now_ms=now,
            ) if self._archive_service is not None else nullcontext({}))
            try:
                with preferences as preference_changes, self._reveal_history(conversation) as reopened:
                    conversation.messages.append(message)
                    self._record_change(conversation, kind="message_deliver", message_id=message["message_id"],
                                        sender_user_id=record.caller_user_id, text=message["text"])
                    linked_record = replace(linked_record, message_version=conversation.change_seq)
                    self._state.call_history[record.call_id] = linked_record
                    self._state.save_runtime_state()
            except Exception:
                del conversation.messages[count:]
                conversation.change_seq, conversation.changes = sequence, changes
                self._state.call_history.pop(record.call_id, None)
                if created:
                    self._state.conversations.pop(conversation.conversation_id, None)
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the call result. Try again.") from None
            self._queue_expiration(conversation, message)
        if self._on_preference_change is not None:
            for user, value in preference_changes.items():
                self._on_preference_change(user, value)
        self._publish_history_reopened(conversation, reopened)
        return linked_record, MessageDeliverPayload(
            conversation.conversation_id, message["message_id"], record.caller_user_id,
            message["text"], created_at_ms=now, call_action=action,
        )

    @contextmanager
    def delete_call_messages(
        self, records: list[CallHistoryRecord], actor: str, for_everyone: bool,
    ) -> Iterator[None]:
        # CallSessionService owns call_history_mutation through durable save.
        affected: dict[str, tuple[ConversationRecord, list[dict]]] = {}
        message_index: CallMessageIndex = {}
        for record in records:
            linked = linked_call_message(self._state, record, message_index)
            if linked is not None:
                conversation, message = linked
                affected.setdefault(conversation.conversation_id, (conversation, []))[1].append(message)
        snapshots = []
        views = {}
        events = []
        try:
            for identifier, (conversation, messages) in affected.items():
                snapshots.append((conversation, conversation.change_seq, list(conversation.changes),
                                  [(message, dict(message)) for message in messages]))
                recipients = conversation.participant_user_ids if for_everyone else [actor]
                for recipient in recipients:
                    events.append((recipient, MessagesDeletedPayload(
                        identifier, messages[0]["message_id"], actor,
                        message_ids=[message["message_id"] for message in messages],
                    )))
                if for_everyone:
                    ids = {message["message_id"] for message in messages}
                    conversation.changes = [change for change in conversation.changes
                                            if change.get("message_id") not in ids]
                    for message in messages:
                        mid, sender, timestamp = (message["message_id"], message["sender_user_id"],
                                                  message.get("created_at_ms", 0))
                        message.clear()
                        message.update(message_id=mid, sender_user_id=sender, created_at_ms=timestamp,
                                       text="", deleted=True)
                        self._record_change(conversation, kind="message_deleted", message_id=mid,
                                            sender_user_id=actor)
                else:
                    key = (actor, identifier)
                    view = self._state.history_views.get(key)
                    views[key] = view
                    hidden = view.hidden_message_ids if view else set()
                    self._state.history_views[key] = ConversationHistoryView(
                        actor, identifier, conversation.change_seq + 1,
                        bool(view and view.hidden_from_list), hidden | {m["message_id"] for m in messages},
                    )
                    self._record_change(conversation, kind="conversation_updated")
            yield
        except Exception:
            for conversation, sequence, changes, messages in snapshots:
                conversation.change_seq, conversation.changes = sequence, changes
                for message, previous in messages:
                    message.clear()
                    message.update(previous)
            for key, view in views.items():
                if view is None:
                    self._state.history_views.pop(key, None)
                else:
                    self._state.history_views[key] = view
            raise
        if self._on_call_message_deleted is not None:
            for recipient, event in events:
                self._on_call_message_deleted(recipient, event)

    def describe(self) -> str:
        return "chat service ready for conversation membership, message persistence and fan-out"

    @staticmethod
    def _group_policy(conversation: ConversationRecord) -> GroupPolicyPayload:
        default = DEFAULT_GROUP_PERMISSIONS
        if not conversation.roles:
            default |= int(GroupPermission.ADD_MEMBERS)
        policy = conversation.group_policy
        allowed = policy.get("allowed", default)
        # Existing rules controlled both video types with the same bit.
        if policy.get("media_version", 1) < GROUP_MEDIA_PERMISSIONS_VERSION and allowed & GroupPermission.VIDEO:
            allowed |= int(GroupPermission.VIDEO_NOTE)
        return GroupPolicyPayload(conversation.conversation_id, allowed,
                                  int(SUPPORTED_GROUP_PERMISSIONS), policy.get("slowmode_seconds", 0),
                                  policy.get("revision", 0))

    def group_policy(self, conversation_id: str, actor: str, allowed: int | None,
                     slowmode_seconds: int | None, revision: int | None) -> tuple[GroupPolicyPayload, ConversationDescriptor | None]:
        if not isinstance(conversation_id, str):
            raise ServiceError(ErrorCode.INVALID_GROUP_POLICY)
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor)
            if conversation.effective_peer_kind != "group":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            current = self._group_policy(conversation)
            if allowed is None and slowmode_seconds is None and revision is None:
                return current, None
            if self._role_of(conversation, actor) not in ("owner", "admin"):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if (type(allowed) is not int or allowed < 0 or allowed & ~int(SUPPORTED_GROUP_PERMISSIONS)
                    or type(slowmode_seconds) is not int or slowmode_seconds not in GROUP_SLOW_MODE_INTERVALS
                    or type(revision) is not int or revision < 0):
                raise ServiceError(ErrorCode.INVALID_GROUP_POLICY)
            if revision != current.revision:
                raise ServiceError(ErrorCode.GROUP_POLICY_CONFLICT)
            if allowed == current.allowed and slowmode_seconds == current.slowmode_seconds:
                return current, None
            previous = conversation.group_policy
            conversation.group_policy = {
                **previous,
                "allowed": allowed, "slowmode_seconds": slowmode_seconds, "revision": revision + 1,
                "media_version": GROUP_MEDIA_PERMISSIONS_VERSION,
            }
            try:
                self._save_conversation_change(conversation)
            except ServiceError:
                conversation.group_policy = previous
                raise
            return self._group_policy(conversation), self._descriptor(conversation)

    @staticmethod
    def _visible_group_tags(conversation: ConversationRecord) -> dict[str, str]:
        tags = conversation.group_policy.get("member_tags", {})
        return {user: tags[user] for user in conversation.participant_user_ids if user in tags}

    def group_member_tags(self, actor: str, request: GroupMemberTagsRequestPayload) -> tuple[dict, ConversationDescriptor | None]:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a member tag of up to 16 characters.")
        if not isinstance(request.conversation_id, str):
            raise invalid
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(request.conversation_id, actor)
            if conversation.effective_peer_kind != "group":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            previous = conversation.group_policy
            revision = previous.get("tag_revision", 0)
            tags = self._visible_group_tags(conversation)
            can_manage = self._role_of(conversation, actor) in ("owner", "admin")
            can_edit_own = can_manage or bool(self._group_policy(conversation).allowed & GroupPermission.EDIT_OWN_TAG)
            result = {"conversation_id": conversation.conversation_id, "tags": tags, "revision": revision,
                      "can_manage": can_manage, "can_edit_own": can_edit_own}
            if request.tag is None and request.revision is None and request.target_user_id == "":
                return result, None
            target = request.target_user_id
            if not isinstance(target, str) or target not in conversation.participant_user_ids:
                raise ServiceError(ErrorCode.CONVERSATION_PARTICIPANT_NOT_PRESENT)
            if not can_manage and not (target == actor and can_edit_own):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if type(request.revision) is not int or request.revision < 0 or not isinstance(request.tag, str):
                raise invalid
            if request.revision != revision:
                raise ServiceError(ErrorCode.GROUP_MEMBER_TAG_CONFLICT, "Member tags changed on another device.")
            tag = request.tag.strip()
            if (len(tag) > 16 or any(ord(char) < 32 or 0xD800 <= ord(char) <= 0xDFFF for char in tag)
                    or len(tag.encode("utf-16-le")) > 32):
                raise invalid
            if tags.get(target, "") == tag:
                return result, None
            if tag:
                tags[target] = tag
            else:
                tags.pop(target, None)
            conversation.group_policy = {**previous, "member_tags": tags, "tag_revision": revision + 1}
            try:
                self._save_conversation_change(conversation)
            except ServiceError:
                conversation.group_policy = previous
                raise
            result["revision"] = revision + 1
            return result, self._descriptor(conversation)

    def update_message_privacy(self, actor: str, request: object) -> tuple[dict, bool]:
        with self._membership_lock, self._delivery_lock:
            return self.message_privacy.update(actor, request)

    def _require_voice_delivery(self, conversation: ConversationRecord, message: dict) -> None:
        if (conversation.effective_peer_kind != "user" or len(conversation.participant_user_ids) != 2
                or not message.get("attachment_id")):
            return
        filename, mime, _ = self._attachment_meta(message)
        if attachment_permission(filename, mime, message.get("document_media")) in (
            GroupPermission.VOICE, GroupPermission.VIDEO_NOTE,
        ):
            sender = message["sender_user_id"]
            recipient = next(user for user in conversation.participant_user_ids if user != sender)
            self._voice_privacy.require_delivery(recipient, sender)

    def _require_group_send(self, conversation: ConversationRecord, message: dict, now: int,
                            *, enforce_interval: bool = True) -> None:
        if conversation.effective_peer_kind != "group" or not conversation.group_policy:
            return
        actor = message["sender_user_id"]
        if self._role_of(conversation, actor) in ("owner", "admin"):
            return
        required = GroupPermission.POLL if message.get("poll") else GroupPermission(0)
        if any(poll_attachment_ids(message)):
            required |= GroupPermission.PHOTO
        if message.get("attachment_id"):
            filename, mime, _ = self._attachment_meta(message)
            required |= attachment_permission(filename, mime, message.get("document_media"))
        if not required:
            required = GroupPermission.TEXT
        self._require_group_send_permission(
            conversation, actor, required, now, enforce_interval=enforce_interval,
        )

    def _require_group_send_permission(
        self, conversation: ConversationRecord, actor: str, required: GroupPermission, now: int,
        *, enforce_interval: bool = True, message_count: int = 1,
    ) -> None:
        if (conversation.effective_peer_kind != "group" or not conversation.group_policy
                or self._role_of(conversation, actor) in ("owner", "admin")):
            return
        policy = self._group_policy(conversation)
        if (policy.allowed & required) != required:
            raise ServiceError(ErrorCode.GROUP_SEND_FORBIDDEN)
        if policy.slowmode_seconds and message_count > 1:
            raise ServiceError(ErrorCode.GROUP_SLOW_MODE, "Send one message at a time in this group.")
        if not enforce_interval or not policy.slowmode_seconds:
            return
        last_time = max((int(row.get("created_at_ms", 0)) for row in conversation.messages
                         if row["sender_user_id"] == actor and not row.get("scheduled")), default=0)
        remaining = last_time + policy.slowmode_seconds * 1000 - now
        if remaining > 0:
            raise ServiceError(ErrorCode.GROUP_SLOW_MODE, f"Try again in {(remaining + 999) // 1000} seconds.")

    @staticmethod
    def _validate_auto_delete_seconds(seconds: int) -> None:
        if type(seconds) is not int or (seconds != 0 and not 5 <= seconds <= 365 * 86400):
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose a valid auto-delete period.")

    def _default_auto_delete(self, actor: str) -> int:
        with self._state.account_settings_lock:
            return int(self._state.account_settings.get(actor, {}).get("default_auto_delete_seconds", 0))

    def update_default_auto_delete(self, actor: str, seconds: int | None) -> int:
        if seconds is None:
            return self._default_auto_delete(actor)
        self._validate_auto_delete_seconds(seconds)
        with self._state.account_settings_lock, self._state.persistence_guard():
            previous = self._state.account_settings.get(actor)
            self._state.account_settings[actor] = {**(previous or {}), "default_auto_delete_seconds": seconds}
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.account_settings.pop(actor)
                else:
                    self._state.account_settings[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the default auto-delete period. Try again.") from None
        return seconds

    def update_auto_delete(self, conversation_id: str, actor: str,
                           seconds: int | None) -> tuple[int, ConversationDescriptor | None]:
        with self._membership_lock, self._delivery_lock, self._state.persistence_guard():
            conversation = self._require_participant(conversation_id, actor)
            if seconds is None:
                return conversation.auto_delete_seconds, None
            self._validate_auto_delete_seconds(seconds)
            self._require_auto_delete_manager(conversation, actor)
            if seconds == conversation.auto_delete_seconds:
                return seconds, None
            previous = conversation.auto_delete_seconds
            conversation.auto_delete_seconds = seconds
            try:
                self._save_conversation_change(conversation)
            except ServiceError:
                conversation.auto_delete_seconds = previous
                raise
            return seconds, self._descriptor(conversation)

    def _require_auto_delete_manager(self, conversation: ConversationRecord, actor: str) -> None:
        if conversation.effective_peer_kind == "user":
            allowed = len(conversation.participant_user_ids) == 2
        else:
            allowed = self._role_of(conversation, actor) in ("owner", "admin")
        if not allowed:
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)

    def apply_default_auto_delete(self, actor: str, ids: list[str]
                                  ) -> tuple[int, list[ConversationDescriptor]]:
        if not isinstance(ids, list) or not 1 <= len(ids) <= 1000 or any(not isinstance(value, str) or not value for value in ids):
            raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
        with (
            self._membership_lock,
            self._delivery_lock,
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            seconds = self._default_auto_delete(actor)
            targets = [self._require_participant(cid, actor) for cid in dict.fromkeys(ids)]
            for conversation in targets:
                if conversation.effective_peer_kind == "channel":
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                self._require_auto_delete_manager(conversation, actor)
            previous = [(conversation, conversation.auto_delete_seconds, conversation.change_seq, list(conversation.changes))
                        for conversation in targets if conversation.auto_delete_seconds != seconds]
            if not previous:
                return seconds, []
            for conversation, _, _, _ in previous:
                conversation.auto_delete_seconds = seconds
                self._record_change(conversation, kind="conversation_updated")
            try:
                self._state.save_runtime_state()
            except Exception:
                for conversation, old_seconds, sequence, changes in previous:
                    conversation.auto_delete_seconds = old_seconds
                    conversation.change_seq = sequence
                    conversation.changes = changes
                raise ServiceError(ErrorCode.UNKNOWN, "Could not apply auto-delete to the selected chats. Try again.") from None
            return seconds, [self._descriptor(conversation) for conversation, _, _, _ in previous]

    def _queue_expiration(self, conversation: ConversationRecord, message: dict) -> None:
        if expires_at := message.get("expires_at_ms"):
            heapq.heappush(self._expiry, (expires_at, conversation.conversation_id, message["message_id"]))

    def expire_messages(self, *, now_ms: int | None = None) -> None:
        now = self._now_ms() if now_ms is None else now_ms
        deleted = []
        orphaned = []
        retry = []
        with self._membership_lock, self._delivery_lock:
            while self._expiry and self._expiry[0][0] <= now:
                expires_at, cid, mid = entry = heapq.heappop(self._expiry)
                conversation = self._state.conversations.get(cid)
                if conversation is None:
                    continue
                message = next((row for row in conversation.messages if row["message_id"] == mid), None)
                if not message or message.get("deleted") or message.get("expires_at_ms") != expires_at:
                    continue
                actor = message["sender_user_id"]
                with self._state.persistence_guard():
                    previous, detached = self._detach_message_attachments(message, message_attachment_ids(message))
                    try:
                        with self._save_message_mutation(conversation, message):
                            created = message["created_at_ms"]
                            message.clear()
                            message.update(message_id=mid, sender_user_id=actor, created_at_ms=created, text="", deleted=True)
                            conversation.changes = [change for change in conversation.changes if change.get("message_id") != mid]
                            self._record_change(conversation, kind="message_deleted", message_id=mid, sender_user_id=actor)
                    except ServiceError:
                        self._state.attachments.update(previous)
                        retry.append(entry)
                        continue
                    orphaned.extend(detached)
                    deleted.append(MessageDeletedPayload(cid, mid, actor))
            for entry in retry:
                heapq.heappush(self._expiry, entry)
        for key in orphaned:
            self._discard_attachment_blob(key)
        if self._on_auto_delete is not None:
            for event in deleted:
                self._on_auto_delete(event)

    def conversation_user_display_names(self, conversation_id: str, viewer: str) -> dict[str, str]:
        with self._state.persistence_guard():
            conversation = self._state.conversations.get(conversation_id)
            if conversation is None or (viewer and not self.conversation_visible(viewer, conversation_id)):
                return {}
            identifiers = set(conversation.participant_user_ids)
            for message in self._visible_history(conversation, viewer):
                if message.get("deleted"):
                    continue
                identifiers.add(message["sender_user_id"])
                if not message.get("forwarded_from_name"):
                    author = message.get("forwarded_from_sender_user_id")
                    if author:
                        identifiers.add(author)
            return {
                identifier: self._state.users[identifier].public_display_name
                for identifier in sorted(identifiers)
                if identifier in self._state.users
            }

    @contextmanager
    def user_name_update(
        self, user_id: str, updates: list[ConversationDescriptor],
    ) -> Iterator[Callable[[], None]]:
        # Entered by Auth while holding its credential lock. Chat never takes
        # that lock, and descriptor readers take only the persistence guard.
        with self._membership_lock, self._delivery_lock, self._state.persistence_guard():
            snapshots = []

            def mark_related() -> None:
                for conversation in self._state.conversations.values():
                    uses_name = user_id in conversation.participant_user_ids or any(
                        (message["sender_user_id"] == user_id
                         or (not message.get("forwarded_from_name")
                             and message.get("forwarded_from_sender_user_id") == user_id))
                        and not message.get("deleted")
                        and not message.get("scheduled") for message in conversation.messages
                    )
                    if not uses_name:
                        continue
                    snapshots.append((conversation, conversation.change_seq, list(conversation.changes)))
                    self._record_change(conversation, kind="conversation_updated")
                    descriptor = self._descriptor(conversation, messages=[])
                    descriptor.full_snapshot = False
                    updates.append(descriptor)

            try:
                yield mark_related
            except Exception:
                for conversation, version, changes in snapshots:
                    conversation.change_seq, conversation.changes = version, changes
                updates.clear()
                raise

    def sync_for_user(self, user_id: str) -> list[ConversationDescriptor]:
        self.release_due_scheduled()
        self.expire_messages()
        return [
            self._descriptor(conversation, viewer_user_id=user_id)
            for conversation in self._state.conversations.values()
            if self.conversation_visible(user_id, conversation.conversation_id)
        ]

    def sync_for_user_since(
        self,
        user_id: str,
        cursors: dict[str, str],
        versions: dict[str, int] | None = None,
        history_limits: dict[str, int] | None = None,
        before_message_ids: dict[str, str] | None = None,
        *,
        conversation_ids: list[str] | None = None,
        preference_versions: dict[str, int] | None = None,
    ) -> list[ConversationDescriptor]:
        versions = versions or {}
        preference_versions = preference_versions or {}
        history_limits = history_limits or {}
        before_message_ids = before_message_ids or {}
        selected = None
        if conversation_ids is not None:
            selected = set(conversation_scope_ids(conversation_ids))
            if any(not self.conversation_visible(user_id, identifier) for identifier in selected):
                raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        self.release_due_scheduled()
        self.expire_messages()
        conversations: list[ConversationDescriptor] = []
        for conversation in self._state.conversations.values():
            if selected is not None and conversation.conversation_id not in selected:
                continue
            if not self.conversation_visible(user_id, conversation.conversation_id):
                continue
            history_limit = int(history_limits.get(conversation.conversation_id, 0))
            if history_limit > 0:
                page, next_before_message_id, has_more = self._message_history_page(
                    conversation,
                    limit=history_limit,
                    before_message_id=before_message_ids.get(conversation.conversation_id, ""),
                    viewer_user_id=user_id,
                )
                conversations.append(
                    self._descriptor(
                        conversation,
                        viewer_user_id=user_id,
                        messages=page,
                        next_before_message_id=next_before_message_id,
                        has_more=has_more,
                    )
                )
                continue
            cursor = cursors.get(conversation.conversation_id, "")
            version = int(versions.get(conversation.conversation_id, 0))
            view = self._state.history_views.get((user_id, conversation.conversation_id))
            view_stale = view is not None and version < view.version
            preference_changed = (
                preference_versions.get(conversation.conversation_id, 0)
                != preference_version(self._state, user_id, conversation.conversation_id)
            )
            # An acknowledged empty history has no last message ID to send.
            # Never infer emptiness from the missing message cursor alone.
            if (not cursor and conversation.conversation_id in versions
                    and version == conversation.change_seq and not view_stale
                    and not preference_changed and not self._visible_history(conversation, user_id)):
                continue
            if not cursor or view_stale:
                conversations.append(self._descriptor(conversation, viewer_user_id=user_id))
                continue
            messages = self._messages_after(conversation, cursor, user_id)
            changes = self._changes_after(conversation, version)
            if messages is None or changes is None:
                conversations.append(self._descriptor(conversation, viewer_user_id=user_id))
            elif messages or changes or preference_changed:
                conversations.append(
                    self._descriptor(conversation, viewer_user_id=user_id, messages=messages, changes=changes)
                )
        return conversations

    @staticmethod
    def is_business_text(message: dict) -> bool:
        text = message.get("text")
        if (not isinstance(text, str) or not text.strip() or message.get("scheduled")
                or message.get("deleted") or any(message.get(key) for key in (
                    "attachment_id", "contact_card", "document_media", "poll", "checklist", "call_action", "pin_action"))):
            return False
        try:
            return (len(text.encode("utf-16-le")) <= 8192
                    and not any(ord(char) < 32 and char not in "\r\n\t" for char in text))
        except UnicodeError:
            return False

    def business_text_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        conversation = self._require_participant(conversation_id, actor)
        try:
            message = self._find_visible_message(conversation, message_id, actor)
        except ServiceError:
            return None
        return message if self.is_business_text(message) else None

    def business_edited_text_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        conversation = self._require_participant(conversation_id, actor)
        if any(self._blocks_profile_pair(actor, peer)
               for peer in conversation.participant_user_ids if peer != actor):
            return None
        return self.business_text_message(conversation_id, actor, message_id)

    def business_message_removed(self, conversation_id: str, actor: str, message_id: str) -> bool:
        conversation = self._require_participant(conversation_id, actor)
        if any(self._blocks_profile_pair(actor, peer)
               for peer in conversation.participant_user_ids if peer != actor):
            return False
        try:
            message = self._find_message(conversation, message_id)
        except ServiceError:
            return False
        return bool(message.get("deleted") or message_id in self.hidden_message_ids(conversation_id, actor))

    def is_business_photo(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.PHOTO)

    def is_business_file(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.FILE)

    def is_business_voice(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.VOICE)

    def is_business_music(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.MUSIC)

    def is_business_video(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.VIDEO)

    def is_business_video_note(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.VIDEO_NOTE)

    def is_business_animation(self, message: dict) -> bool:
        return self._is_business_attachment(message, permission=GroupPermission.GIF)

    def is_business_sticker(self, message: dict) -> bool:
        return self._is_business_attachment(
            message, permission=GroupPermission.GIF, sticker_only=True)

    def _is_business_attachment(self, message: dict, *, permission: GroupPermission,
                                sticker_only: bool = False) -> bool:
        text = message.get("text")
        attachment = self._state.attachments.get(message.get("attachment_id", ""))
        if (not isinstance(text, str) or attachment is None or message.get("scheduled")
                or message.get("deleted") or any(message.get(key) for key in (
                    "contact_card", "poll", "checklist", "call_action", "pin_action"))
                or not isinstance(attachment.mime_type, str)
                or type(attachment.size_bytes) is not int
                or not 0 < attachment.size_bytes <= MAX_CHUNKED_UPLOAD_BYTES
                or not isinstance(attachment.filename, str) or not attachment.filename
                or attachment_permission(attachment.filename, attachment.mime_type,
                                         message.get("document_media")) != permission):
            return False
        mime = attachment.mime_type.split(";", 1)[0].strip().lower()
        if permission == GroupPermission.PHOTO and mime not in ("image/png", "image/jpeg"):
            return False
        # Group GIF rights cover both domains; Bot reads keep their canonical types separate.
        if permission == GroupPermission.GIF:
            allowed_mimes = (("image/webp", "application/x-tgsticker", "video/webm")
                             if sticker_only else ("image/gif", "video/mp4"))
            if mime not in allowed_mimes or (sticker_only and message.get("document_media") is None):
                return False
        try:
            if permission in (GroupPermission.FILE, GroupPermission.VOICE,
                              GroupPermission.MUSIC, GroupPermission.VIDEO,
                              GroupPermission.VIDEO_NOTE, GroupPermission.GIF):
                if (not mime or len(mime.encode("utf-8")) > 255
                        or any(ord(char) < 32 for char in mime)):
                    return False
                document = message.get("document_media")
                kinds = {
                    GroupPermission.FILE: ("regular", "file"),
                    GroupPermission.VOICE: ("voice",),
                    GroupPermission.MUSIC: ("regular", "music"),
                    GroupPermission.VIDEO: ("regular",),
                    GroupPermission.VIDEO_NOTE: ("video_note",),
                    GroupPermission.GIF: ("sticker",) if sticker_only else ("regular", "animation"),
                }[permission]
                if document is not None and validate_document_media(document, mime)["kind"] not in kinds:
                    return False
            return (len(text.encode("utf-16-le")) <= 8192
                    and len(attachment.filename.encode("utf-8")) <= 4096
                    and not any(ord(char) < 32 for char in attachment.filename)
                    and not any(ord(char) < 32 and char not in "\r\n\t" for char in text))
        except (UnicodeError, ServiceError):
            return False

    def business_photo_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.PHOTO)

    def business_file_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.FILE)

    def business_voice_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.VOICE)

    def business_music_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.MUSIC)

    def business_video_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.VIDEO)

    def business_video_note_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.VIDEO_NOTE)

    def business_animation_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.GIF)

    def business_sticker_message(self, conversation_id: str, actor: str, message_id: str) -> dict | None:
        return self._business_attachment_message(
            conversation_id, actor, message_id, permission=GroupPermission.GIF, sticker_only=True)

    def _business_attachment_message(self, conversation_id: str, actor: str,
                                     message_id: str, *, permission: GroupPermission,
                                     sticker_only: bool = False) -> dict | None:
        conversation = self._require_participant(conversation_id, actor)
        if (conversation.effective_peer_kind != "user"
                or len(conversation.participant_user_ids) != 2
                or any(self._blocks_profile_pair(actor, peer)
                       for peer in conversation.participant_user_ids if peer != actor)):
            return None
        try:
            message = self._find_visible_message(conversation, message_id, actor)
        except ServiceError:
            return None
        return message if self._is_business_attachment(
            message, permission=permission, sticker_only=sticker_only) else None

    def business_sent_message(self, conversation_id: str, owner: str,
                              message_id: str, bot_id: str) -> dict | None:
        conversation = self._require_participant(conversation_id, owner)
        try:
            message = self._find_visible_message(conversation, message_id, owner)
        except ServiceError:
            return None
        author = stored_bot_author(message.get("business_bot"))
        if (message.get("scheduled") or message.get("deleted")
                or message["sender_user_id"] != owner or author is None or author["id"] != bot_id):
            return None
        return message

    def business_received_message(self, conversation_id: str, owner: str,
                                  message_id: str, peer: str) -> dict | None:
        conversation = self._require_participant(conversation_id, owner)
        if (conversation.effective_peer_kind != "user" or len(conversation.participant_user_ids) != 2
                or peer == owner or peer not in conversation.participant_user_ids):
            return None
        try:
            message = self._find_visible_message(conversation, message_id, owner)
        except ServiceError:
            return None
        if (message.get("scheduled") or message.get("deleted") or message["sender_user_id"] != peer
                or message.get("call_action") is not None or message.get("pin_action") is not None):
            return None
        stored_bot_author(message.get("business_bot"))
        return message

    def business_chat_recent(self, conversation_id: str, actor: str) -> bool:
        conversation = self._require_participant(conversation_id, actor)
        now = self._now_ms()
        return any(not message.get("scheduled") and not message.get("deleted")
                   and 0 <= now - int(message.get("created_at_ms", 0)) < 86400_000
                   for message in self._visible_history(conversation, actor))

    def business_reply_recent(self, conversation_id: str, actor: str, peer: str) -> bool:
        conversation = self._require_participant(conversation_id, actor)
        now = self._now_ms()
        return any(message.get("sender_user_id") == peer and not message.get("scheduled")
                   and not message.get("deleted") and not message.get("business_bot")
                   and 0 <= now - int(message.get("created_at_ms", 0)) < 86400_000
                   for message in self._visible_history(conversation, actor))

    def send_business_text(self, conversation_id: str, owner: str, text: str, reply_to: str,
                           author: dict, receipt_scope: Callable[[dict], AbstractContextManager[None]]
                           ) -> MessageDeliverPayload:
        delivery, _ = self._send_text(
            conversation_id=conversation_id, sender_user_id=owner, text=text,
            reply_to_message_id=reply_to, silent=False, scheduled_at_ms=0, formatting=None,
            clear_draft=False, request_id="", _business_bot=author, _bot_receipt=receipt_scope,
        )
        return delivery

    def send_message(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        text: str,
        reply_to_message_id: str = "",
        silent: bool = False,
        scheduled_at_ms: int = 0,
        formatting: dict | None = None,
        schedule_repeat_period: int = 0,
        clear_draft: bool = True,
    ) -> MessageDeliverPayload:
        delivery, _ = self._send_text(
            conversation_id=conversation_id,
            sender_user_id=sender_user_id,
            text=text,
            reply_to_message_id=reply_to_message_id,
            silent=silent,
            scheduled_at_ms=scheduled_at_ms,
            formatting=formatting,
            schedule_repeat_period=schedule_repeat_period,
            clear_draft=clear_draft,
            request_id="",
        )
        return delivery

    def send_message_once(
        self,
        *,
        request_id: str,
        conversation_id: str,
        sender_user_id: str,
        text: str,
        reply_to_message_id: str = "",
        silent: bool = False,
        scheduled_at_ms: int = 0,
        formatting: dict | None = None,
        schedule_repeat_period: int = 0,
        clear_draft: bool = True,
    ) -> tuple[MessageDeliverPayload, bool]:
        if not validate_send_request_id(request_id):
            raise ServiceError(
                ErrorCode.INVALID_INPUT_PAYLOAD, "A message operation identifier is required."
            )
        return self._send_text(
            conversation_id=conversation_id,
            sender_user_id=sender_user_id,
            text=text,
            reply_to_message_id=reply_to_message_id,
            silent=silent,
            scheduled_at_ms=scheduled_at_ms,
            formatting=formatting,
            schedule_repeat_period=schedule_repeat_period,
            clear_draft=clear_draft,
            request_id=request_id,
        )

    @staticmethod
    def _preflight_targets(targets_input: list[dict[str, str]]) -> list[tuple[str, str]]:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not isinstance(targets_input, list) or not 1 <= len(targets_input) <= 100:
            raise invalid
        targets = []
        unique = set()
        for target in targets_input:
            if not isinstance(target, dict) or set(target) - {"conversation_id", "target_user_id"}:
                raise invalid
            key = (target.get("conversation_id", ""), target.get("target_user_id", ""))
            if (any(not isinstance(value, str) or len(value) > 128 or "\0" in value for value in key)
                    or bool(key[0]) == bool(key[1]) or key in unique):
                raise invalid
            unique.add(key)
            targets.append(key)
        return targets

    def _preflight_conversation(
        self, actor: str, conversation_id: str, target_user_id: str,
    ) -> ConversationRecord:
        if conversation_id:
            conversation = self.require_message_delivery(conversation_id, actor)
        else:
            if target_user_id not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            conversation = self._direct_conversation(actor, target_user_id)
            if conversation is not None:
                self.require_message_delivery(conversation.conversation_id, actor)
            else:
                conversation = ConversationRecord(
                    conversation_id="", peer_kind="user",
                    participant_user_ids=[actor] if actor == target_user_id else [actor, target_user_id],
                )
                self._require_private_delivery(conversation, actor)
        return conversation

    def preflight_photo(self, actor: str, request: MessagePhotoPreflightRequestPayload) -> dict:
        """Read photo/comment authority without allocating chats, uploads or receipts."""
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        targets = self._preflight_targets(request.targets)
        if (not isinstance(request.filename, str) or not isinstance(request.mime_type, str)
                or type(request.size_bytes) is not int
                or not isinstance(request.caption, str) or not request.caption.strip()
                or not isinstance(request.comment, str)
                or (request.comment and not request.comment.strip())
                or type(request.silent) is not bool
                or type(request.scheduled_at_ms) is not int
                or not 0 <= request.scheduled_at_ms <= 253_402_300_799_999):
            raise invalid
        validate_photo_metadata(request.filename, request.mime_type, request.size_bytes)
        message_formatting(request.caption, {})
        message_formatting(request.comment, {} if request.formatting is None else request.formatting)
        required = GroupPermission.PHOTO
        if request.comment:
            required |= GroupPermission.TEXT
        checks = []
        with self.message_mutation():
            now = self._now_ms()
            for conversation_id, target_user_id in targets:
                row = {"conversation_id": conversation_id, "target_user_id": target_user_id,
                       "allowed": True, "error_code": "", "error_message": ""}
                try:
                    conversation = self._preflight_conversation(actor, conversation_id, target_user_id)
                    self.message_privacy.require_delivery(conversation, actor)
                    self._require_group_send_permission(
                        conversation, actor, required, now,
                        enforce_interval=True, message_count=2 if request.comment else 1,
                    )
                except ServiceError as error:
                    row.update(allowed=False, error_code=error.code.value, error_message=error.human_message)
                checks.append(row)
        return {"checks": checks}

    def preflight_text(self, actor: str, request: MessageTextPreflightRequestPayload) -> dict:
        """Check original text targets without opening chats or allocating send state."""
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if (not isinstance(request.targets, list) or not 1 <= len(request.targets) <= 100
                or not isinstance(request.text, str) or not request.text.strip()
                or not isinstance(request.reply_to_message_id, str)
                or len(request.reply_to_message_id) > 128 or "\0" in request.reply_to_message_id
                or type(request.silent) is not bool
                or type(request.scheduled_at_ms) is not int
                or not 0 <= request.scheduled_at_ms <= 253_402_300_799_999):
            raise invalid
        validate_clear_draft(request.clear_draft)
        period = validate_schedule_repeat_period(request.schedule_repeat_period)
        if period and not request.scheduled_at_ms:
            raise invalid
        # Even a plain comment uses the existing UTF-16 text/range limits.
        message_formatting(request.text, {} if request.formatting is None else request.formatting)
        targets = self._preflight_targets(request.targets)
        checks = []
        # This established guard orders policy domains before persistence. None
        # of the checks below stores a receipt, message, draft or slow-mode state.
        with self.message_mutation():
            now = self._now_ms()
            for conversation_id, target_user_id in targets:
                row = {"conversation_id": conversation_id, "target_user_id": target_user_id,
                       "allowed": True, "error_code": "", "error_message": ""}
                try:
                    conversation = self._preflight_conversation(actor, conversation_id, target_user_id)
                    self._require_schedule_repeat(actor, period)
                    if request.reply_to_message_id:
                        reply = self._find_visible_message(conversation, request.reply_to_message_id, actor)
                        if reply.get("deleted"):
                            raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
                    self.message_privacy.require_delivery(conversation, actor)
                    self._require_group_send(
                        conversation, {"sender_user_id": actor, "text": request.text}, now,
                        enforce_interval=request.scheduled_at_ms <= now,
                    )
                except ServiceError as error:
                    row.update(allowed=False, error_code=error.code.value, error_message=error.human_message)
                checks.append(row)
        return {"checks": checks}

    def _send_text(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        text: str,
        reply_to_message_id: str,
        silent: bool,
        scheduled_at_ms: int,
        formatting: dict | None,
        request_id: str,
        schedule_repeat_period: int = 0,
        clear_draft: bool = True,
        _business_bot: dict | None = None,
        _bot_receipt: Callable[[dict], AbstractContextManager[None]] | None = None,
    ) -> tuple[MessageDeliverPayload, bool]:
        if not all(
            isinstance(value, str) for value in (conversation_id, text, reply_to_message_id)
        ):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if (_business_bot is None) != (_bot_receipt is None):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if _business_bot is not None:
            _business_bot = stored_bot_author(_business_bot)
            if _business_bot["id"] == sender_user_id or request_id:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        clear_draft = validate_clear_draft(clear_draft)
        period = validate_schedule_repeat_period(schedule_repeat_period)
        if period and (
            type(scheduled_at_ms) is not int or not 0 < scheduled_at_ms <= 253_402_300_799_999
        ):
            raise ServiceError(
                ErrorCode.INVALID_INPUT_PAYLOAD,
                "Choose a scheduled time for the repeating message.",
            )
        with self._membership_lock, self._delivery_lock:
            key = (sender_user_id, request_id)
            previous = self._state.message_send_receipts.get(key) if request_id else None
            conversation = (
                self._require_participant(conversation_id, sender_user_id)
                if previous
                else self.require_message_delivery(conversation_id, sender_user_id)
            )
            if not text.strip():
                raise ServiceError(ErrorCode.EMPTY_MESSAGE)
            formatting = message_formatting(text, formatting)
            scheduled_at_ms = max(0, int(scheduled_at_ms or 0))
            fingerprint = (
                send_intent_fingerprint(
                    conversation_id,
                    text,
                    reply_to_message_id,
                    silent,
                    scheduled_at_ms,
                    formatting,
                    period,
                    clear_draft,
                )
                if request_id
                else ""
            )
            if previous:
                message = self._receipt_message(
                    previous, conversation, sender_user_id, request_id, fingerprint,
                    allow_schedule=True,
                )
                return self._message_delivery(conversation_id, message), True
            self._require_schedule_repeat(sender_user_id, period)
            if reply_to_message_id:
                reply_to = self._find_visible_message(
                    conversation, reply_to_message_id, sender_user_id
                )
                if reply_to.get("deleted"):
                    raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
            now_ms = self._now_ms()
            is_scheduled = scheduled_at_ms > now_ms
            message = {
                "message_id": self._allocate_message_id(conversation),
                "sender_user_id": sender_user_id,
                "text": text,
                "created_at_ms": scheduled_at_ms if is_scheduled else now_ms,
                "silent": bool(silent),
                "scheduled_at_ms": scheduled_at_ms if is_scheduled else 0,
                "scheduled": is_scheduled,
            }
            if _business_bot is not None:
                message["business_bot"] = _business_bot
            if reply_to_message_id:
                message["reply_to_message_id"] = reply_to_message_id
            if period:
                message["schedule_repeat_period"] = period
            if formatting:
                message["formatting"] = formatting
            receipt = None
            if request_id:
                message["send_request_id"] = request_id
                receipt = MessageSendReceipt(
                    sender_user_id,
                    request_id,
                    conversation_id,
                    message["message_id"],
                    fingerprint,
                )
            with _bot_receipt(message) if _bot_receipt is not None else nullcontext():
                self._commit_new_message(conversation, message, now_ms, send_receipt=receipt)
            return self._message_delivery(conversation_id, message), False

    def _receipt_message(
        self, receipt: MessageSendReceipt, conversation: ConversationRecord,
        actor: str, request_id: str, fingerprint: str, *, allow_schedule: bool = False,
        conflict_message: str = "This message operation was already used for different content.",
    ) -> dict:
        if receipt.conversation_id != conversation.conversation_id or receipt.fingerprint != fingerprint:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, conflict_message)
        try:
            message = self._find_visible_message(
                conversation, receipt.message_id, actor, allow_schedule=allow_schedule,
            )
        except ServiceError as error:
            if error.code != ErrorCode.UNKNOWN_MESSAGE:
                raise
            raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED) from None
        if (receipt.user_id != actor or receipt.request_id != request_id
                or message.get("deleted") or message.get("send_request_id") != request_id
                or message.get("sender_user_id") != actor):
            raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
        return message

    def send_contact_card(self, conversation_id: str, actor: str, contact: ContactCardPayload) -> MessageDeliverPayload:
        if not isinstance(conversation_id, str) or not conversation_id:
            raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
        conversation = self.require_message_delivery(conversation_id, actor)
        text = f"{contact.display_name} (@{contact.username})" if contact.username else contact.display_name
        now = self._now_ms()
        mid = self._allocate_message_id(conversation)
        self._commit_new_message(conversation, {
            "message_id": mid, "sender_user_id": actor, "text": text, "created_at_ms": now,
            "contact_card": asdict(contact),
        }, now)
        return MessageDeliverPayload(conversation_id, mid, actor, text, created_at_ms=now, contact_card=contact)

    def send_contact_card_once(
        self,
        actor: str,
        intent: ContactCardIntent,
        resolve_contact: Callable[[], ContactCardPayload],
    ) -> tuple[MessageDeliverPayload, bool]:
        with self._membership_lock, self._delivery_lock:
            previous = self._contact_card_receipt(actor, intent)
            if previous is not None:
                return previous, True
        # Contacts owns a separate lock. Never acquire it under chat locks.
        try:
            contact = resolve_contact()
        except ServiceError:
            # A concurrent identical request may commit before contact removal.
            with self._membership_lock, self._delivery_lock:
                previous = self._contact_card_receipt(actor, intent)
                if previous is not None:
                    return previous, True
            raise
        with self._membership_lock, self._delivery_lock:
            previous = self._contact_card_receipt(actor, intent)
            if previous is not None:
                return previous, True
            conversation = self.require_message_delivery(intent.conversation_id, actor)
            text = (
                f"{contact.display_name} (@{contact.username})"
                if contact.username else contact.display_name
            )
            now_ms = self._now_ms()
            message = {
                "message_id": self._allocate_message_id(conversation),
                "sender_user_id": actor,
                "text": text,
                "created_at_ms": now_ms,
                "contact_card": asdict(contact),
                "send_request_id": intent.request_id,
            }
            receipt = MessageSendReceipt(
                actor, intent.request_id, intent.conversation_id,
                message["message_id"], intent.fingerprint(),
            )
            self._commit_new_message(conversation, message, now_ms, send_receipt=receipt)
            return self._message_delivery(intent.conversation_id, message), False

    def _contact_card_receipt(
        self, actor: str, intent: ContactCardIntent,
    ) -> MessageDeliverPayload | None:
        previous = self._state.message_send_receipts.get((actor, intent.request_id))
        if previous is None:
            return None
        conversation = self._require_participant(intent.conversation_id, actor)
        message = self._receipt_message(
            previous, conversation, actor, intent.request_id, intent.fingerprint(),
        )
        contact = self._contact_card(message)
        if contact is None:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return self._message_delivery(intent.conversation_id, message)

    @staticmethod
    def _contact_card(message: dict) -> ContactCardPayload | None:
        card = message.get("contact_card")
        if not card or message.get("deleted"):
            return None
        return ContactVcardPayload(**card) if "vcard" in card else ContactCardPayload(**card)

    def _commit_new_message(self, conversation: ConversationRecord, message: dict, now_ms: int,
                            *, send_receipt: MessageSendReceipt | None = None) -> None:
        self._commit_new_messages(conversation, [message], now_ms, send_receipt=send_receipt)

    def send_quick_reply(self, conversation_id: str, actor: str, reply: dict, send_key: str) -> tuple[list[MessageDeliverPayload], bool]:
        with self._membership_lock, self._delivery_lock:
            conversation = self.require_message_delivery(conversation_id, actor)
            if conversation.effective_peer_kind != "user":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND, "Use quick replies in a private chat.")
            fingerprint = intent_fingerprint({
                "kind": "quick_reply", "conversation_id": conversation_id,
                "id": reply["id"], "revision": reply["revision"],
            })
            previous = self._state.message_send_receipts.get((actor, send_key))
            if previous is not None:
                if (previous.conversation_id != conversation_id
                        or previous.fingerprint != fingerprint):
                    raise ServiceError(
                        ErrorCode.QUICK_REPLY_CONFLICT,
                        "This send was already used for another shortcut or destination.",
                    )
                # Cleared messages stay cleared; replay acknowledges the committed batch.
                return [], True
            # Retain replay support for messages committed before durable batch receipts.
            for item in reversed(conversation.messages):
                if item.get("quick_reply_send_key") == send_key and item["sender_user_id"] == actor:
                    if (item["quick_reply_id"], item["quick_reply_revision"]) != (reply["id"], reply["revision"]):
                        raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "This send was already used for another shortcut.")
                    return [], True
            now = self._now_ms()
            templates = [{**item, "quick_reply_send_key": send_key,
                          "quick_reply_id": reply["id"], "quick_reply_revision": reply["revision"]}
                         for item in reply["messages"]]
            messages, attachments = self._prepare_template_messages(conversation, actor, templates, now)
            receipt = MessageSendReceipt(
                actor, send_key, conversation_id, messages[0]["message_id"], fingerprint,
            )
            if attachments:
                self._commit_attachment_message(
                    conversation, messages[0], attachments[0], now_ms=now,
                    additional=tuple(attachments[1:]), additional_messages=tuple(messages[1:]),
                    send_receipt=receipt,
                )
            else:
                self._commit_new_messages(conversation, messages, now, send_receipt=receipt)
            return [self._message_delivery(conversation_id, item) for item in messages], False

    def _prepare_template_messages(self, conversation: ConversationRecord, actor: str,
                                   templates: list[dict], now_ms: int) -> tuple[list[dict], list[AttachmentRecord]]:
        messages = []
        attachments = []
        pending_blob = ""
        counts = photo_group_sizes(templates)
        used = set(counts) | {message.get("grouped_id", "") for message in conversation.messages}
        group_ids = {}
        for identifier, count in counts.items():
            if count < 2:
                continue
            replacement = optional_media_group_id(new_media_group_id())
            if not replacement or replacement in used:
                raise ServiceError(ErrorCode.UNKNOWN, "The photo group could not be copied.")
            used.add(replacement)
            group_ids[identifier] = replacement
        try:
            for item in templates:
                message = {
                    key: item[key] for key in (
                        "text", "formatting", "business_reply", "quick_reply_send_key",
                        "quick_reply_id", "quick_reply_revision",
                    ) if key in item
                }
                if item.get("grouped_id") in group_ids:
                    message["grouped_id"] = group_ids[item["grouped_id"]]
                message.update(message_id=self._allocate_message_id(conversation),
                               sender_user_id=actor, created_at_ms=now_ms)
                media_kind = next((kind for kind in ("sticker", "gif", "photo", "file", "voice", "video_note")
                                   if item.get(kind)), None)
                if media_kind:
                    media = item[media_kind]
                    content_key = media_kind + "_content_b64"
                    content_b64 = item[content_key]
                    attachment_id = "att_" + secrets.token_hex(16)
                    contents = base64.b64decode(content_b64, validate=True)
                    pending_blob = f"{attachment_id}.bin"
                    storage_key = self._attachment_store.put(attachment_id, contents)
                    attachments.append(AttachmentRecord(
                        attachment_id=attachment_id, conversation_id=conversation.conversation_id,
                        uploader_user_id=actor, filename=media["filename"],
                        mime_type=media["mime_type"], size_bytes=len(contents),
                        content_b64="" if storage_key else content_b64, storage_key=storage_key,
                    ))
                    pending_blob = ""
                    message["attachment_id"] = attachment_id
                    if "document_media" in media:
                        message["document_media"] = deepcopy(media["document_media"])
                messages.append(message)
        except (OSError, ValueError):
            self._discard_attachment_blob(pending_blob)
            for attachment in attachments:
                self._discard_attachment_blob(attachment.storage_key)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not prepare the template attachments.") from None
        return messages, attachments

    def send_story_reply(self, actor: str, recipient: str, story_id: str,
                         text: str, send_key: str, formatting: dict | None
                         ) -> tuple[MessageDeliverPayload, list[tuple[str, ConversationDescriptor]], bool]:
        if (not isinstance(text, str) or not text.strip() or len(text) > 4096
                or len(text.encode("utf-16-le", errors="surrogatepass")) > 8192
                or any(0xD800 <= ord(char) <= 0xDFFF for char in text)
                or not isinstance(send_key, str) or not re.fullmatch(r"[0-9a-f]{32}", send_key)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a valid reply to this story.")
        formatting = message_formatting(text, formatting)
        descriptor, updates = self.open_direct(actor, recipient)
        with self._membership_lock, self._delivery_lock:
            conversation = self.require_message_delivery(descriptor.conversation_id, actor)
            replayed = False
            for row in reversed(conversation.messages):
                if row.get("story_reply_send_key") == send_key and row["sender_user_id"] == actor:
                    if row.get("story_reply_to_id") != story_id or row["text"] != text or row.get("formatting") != formatting:
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "This send was already used for a different reply.")
                    message = row
                    replayed = True
                    break
            else:
                now = self._now_ms()
                message = {
                    "message_id": self._allocate_message_id(conversation), "sender_user_id": actor,
                    "text": text, "created_at_ms": now, "formatting": formatting,
                    "story_reply_to_id": story_id, "story_reply_send_key": send_key,
                }
                self._commit_new_message(conversation, message, now)
            return MessageDeliverPayload(
                conversation.conversation_id, message["message_id"], actor, text,
                created_at_ms=message["created_at_ms"], formatting=formatting, story_reply_to_id=story_id,
            ), updates, replayed

    def _commit_new_messages(
        self,
        conversation: ConversationRecord,
        messages: list[dict],
        now_ms: int,
        *,
        forward_source: tuple[str, str] | None = None,
        additional_forward_sources: tuple[tuple[str, str], ...] = (),
        send_receipt: MessageSendReceipt | None = None,
    ) -> None:
        first = messages[0]
        if additional_forward_sources and (forward_source is None
                or len(additional_forward_sources) + 1 != len(messages)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if (send_receipt is not None and send_receipt.message_ids
                and send_receipt.message_ids != tuple(message["message_id"] for message in messages)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        scheduled = first.get("scheduled")
        try:
            with self.message_mutation():
                actor = first["sender_user_id"]
                if (
                    self.require_message_delivery(conversation.conversation_id, actor)
                    is not conversation
                ):
                    raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
                self.message_privacy.require_delivery(conversation, actor)
                periods = [
                    validate_schedule_repeat_period(message.get("schedule_repeat_period", 0))
                    for message in messages
                ]
                if any(periods):
                    if len(messages) != 1:
                        raise ServiceError(
                            ErrorCode.INVALID_INPUT_PAYLOAD, "Repeat one message at a time."
                        )
                    self._require_schedule_repeat(actor, periods[0])
                for message in messages:
                    self._require_voice_delivery(conversation, message)
                    self._require_group_send(
                        conversation, message, now_ms, enforce_interval=not scheduled
                    )
                    initialize_media_read(message)
                if forward_source is not None:
                    for source_conversation, source_message in (forward_source, *additional_forward_sources):
                        source = self._require_participant(source_conversation, actor)
                        if self._find_visible_message(source, source_message, actor).get("deleted"):
                            raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
                replies, reply_attachments = (
                    ([], []) if scheduled or first.get("business_bot")
                    else self._business_responses(conversation, actor, now_ms)
                )
                with self._staged_attachments(tuple(reply_attachments)):
                    messages = [*messages, *replies]
                    next_scheduled = (
                        self._next_repeated_message(conversation, first, now_ms)
                        if not scheduled
                        else None
                    )
                    if not scheduled and periods[0]:
                        first["schedule_repeat_period"] = 0
                    preferences = (
                        self._archive_service.incoming_message(
                            conversation,
                            actor,
                            first=not any(not item.get("scheduled") for item in conversation.messages),
                            now_ms=now_ms,
                        )
                        if self._archive_service is not None and not scheduled
                        else nullcontext({})
                    )
                    reveal = nullcontext(()) if scheduled else self._reveal_history(conversation)
                    with preferences as changes, reveal as reopened, self._state.persistence_guard():
                        if not scheduled:
                            for message in messages:
                                initialize_mentions(
                                    conversation, message, self._state.users,
                                    self._visible_history(conversation, message["sender_user_id"]),
                                )
                        if not scheduled and conversation.auto_delete_seconds:
                            for message in messages:
                                message["expires_at_ms"] = (
                                    now_ms + conversation.auto_delete_seconds * 1000
                                )
                        receipt_key = None
                        if send_receipt is not None:
                            receipt_key = (send_receipt.user_id, send_receipt.request_id)
                            if (
                                receipt_key in self._state.message_send_receipts
                                or send_receipt.user_id != actor
                                or send_receipt.conversation_id != conversation.conversation_id
                                or send_receipt.message_id != first["message_id"]
                            ):
                                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                        previous_message_count = len(conversation.messages)
                        previous_sequence = conversation.change_seq
                        previous_changes = list(conversation.changes)
                        with (self._stage_business_bot_messages(conversation, messages)
                              if self._stage_business_bot_messages is not None else nullcontext()):
                            try:
                                if receipt_key is not None:
                                    self._state.message_send_receipts[receipt_key] = send_receipt
                                conversation.messages.extend(messages)
                                if next_scheduled is not None:
                                    conversation.messages.append(next_scheduled)
                                if not scheduled:
                                    # A forwarded album needs every member in missed deltas.
                                    changes_to_record = messages if additional_forward_sources else [first]
                                    for delivered in changes_to_record:
                                        self._record_change(
                                            conversation, kind="message_deliver",
                                            message_id=delivered["message_id"],
                                            sender_user_id=delivered["sender_user_id"], text=delivered["text"],
                                        )
                                self._save_message_batch()
                            except Exception:
                                del conversation.messages[previous_message_count:]
                                conversation.change_seq = previous_sequence
                                conversation.changes = previous_changes
                                if receipt_key is not None:
                                    self._state.message_send_receipts.pop(receipt_key, None)
                                raise
                    for message in messages:
                        if scheduled:
                            self._schedule_revision += 1
                            heapq.heappush(
                                self._scheduled,
                                (
                                    message["scheduled_at_ms"],
                                    conversation.conversation_id,
                                    message["message_id"],
                                ),
                            )
                        else:
                            self._queue_expiration(conversation, message)
                    if next_scheduled is not None:
                        self._schedule_revision += 1
                        self._queue_repeated_message(conversation, next_scheduled)
        except ServiceError:
            raise
        except Exception:
            raise ServiceError(
                ErrorCode.UNKNOWN, "Could not save the message. Try again."
            ) from None
        if self._on_preference_change is not None:
            for user, value in changes.items():
                self._on_preference_change(user, value)
        self._publish_history_reopened(conversation, reopened)
        self._publish_business_responses(conversation, replies)
        if next_scheduled is not None:
            self._notify_scheduled_queue_change(conversation.conversation_id, actor)

    def _business_responses(self, conversation: ConversationRecord, customer: str,
                            now_ms: int) -> tuple[list[dict], list[AttachmentRecord]]:
        if (self._business_automation is None or conversation.effective_peer_kind != "user"
                or len(conversation.participant_user_ids) != 2):
            return [], []
        owner = next(peer for peer in conversation.participant_user_ids if peer != customer)
        try:
            self.require_message_delivery(conversation.conversation_id, owner)
        except ServiceError:
            return [], []
        templates = self._business_automation.reply(
            owner, customer, conversation.messages, now_ms, is_online=self._is_online,
        )
        return self._prepare_template_messages(conversation, owner, templates, now_ms)

    def _publish_business_responses(self, conversation: ConversationRecord, replies: list[dict]) -> None:
        if self._on_business_reply is not None:
            for reply in replies:
                try:
                    self._on_business_reply(self._message_delivery(conversation.conversation_id, reply))
                except Exception:
                    logging.getLogger(__name__).exception("Could not publish a committed automatic reply")

    def commit_poll_message(self, conversation: ConversationRecord, message: dict, now_ms: int,
                            photo_b64: str, option_photos_b64: list[str], explanation_photo_b64: str) -> None:
        self.require_message_delivery(conversation.conversation_id, message["sender_user_id"])
        uploads = [photo_b64, explanation_photo_b64, *option_photos_b64]
        if not any(uploads):
            self._commit_new_message(conversation, message, now_ms)
            return
        if sum(map(len, uploads)) > ((MAX_ATTACHMENT_SIZE_BYTES + 2) // 3 + len(uploads)) * 4:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
        images = [self._decode_poll_photo(encoded) if encoded else b"" for encoded in uploads]
        if sum(map(len, images)) > MAX_ATTACHMENT_SIZE_BYTES:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
        attachments = []
        image_ids = []
        try:
            for encoded, image in zip(uploads, images):
                if not image:
                    image_ids.append("")
                    continue
                photo_id = "att_" + secrets.token_hex(16)
                image_ids.append(photo_id)
                storage_key = self._attachment_store.put(photo_id, image)
                attachments.append(AttachmentRecord(
                    attachment_id=photo_id, conversation_id=conversation.conversation_id,
                    uploader_user_id=message["sender_user_id"], filename="poll-photo.png",
                    mime_type="image/png", size_bytes=len(image), content_b64="" if storage_key else encoded,
                    storage_key=storage_key,
                ))
            if image_ids[0]:
                message["attachment_id"] = image_ids[0]
            if image_ids[1]:
                message["poll"]["explanation_photo_id"] = image_ids[1]
            if any(image_ids[2:]):
                message["poll"]["option_photo_ids"] = image_ids[2:]
            self._commit_attachment_message(conversation, message, attachments[0],
                                            now_ms=now_ms, additional=tuple(attachments[1:]))
        except OSError:
            for image_id in filter(None, image_ids):
                self._discard_attachment_blob(f"{image_id}.bin")
            raise ServiceError(ErrorCode.UNKNOWN, "Could not store the poll photos. Try again.") from None

    @staticmethod
    def _decode_poll_photo(photo_b64: str) -> bytes:
        limit = MAX_ATTACHMENT_SIZE_BYTES
        if len(photo_b64) > ((limit + 2) // 3) * 4:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
        try:
            image = base64.b64decode(photo_b64, validate=True)
        except (binascii.Error, ValueError) as exc:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from exc
        if len(image) > limit:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
        if (len(image) < 45 or not image.startswith(b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR")
                or not image.endswith(b"\x00\x00\x00\x00IEND\xaeB`\x82")
                or not 1 <= int.from_bytes(image[16:20], "big") <= 480
                or not 1 <= int.from_bytes(image[20:24], "big") <= 480):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        return image

    def _discard_attachment_blob(self, key: str) -> None:
        try:
            self._attachment_store.discard(key)
        except OSError:
            pass

    def _retained_attachment_locations(self, ids: set[str], *, excluding: dict | None = None) -> dict[str, set[str]]:
        locations: dict[str, set[str]] = {}
        if not ids:
            return locations
        for conversation in self._state.conversations.copy().values():
            for message in conversation.messages:
                if message is excluding or message.get("deleted"):
                    continue
                for attachment_id in ids.intersection(message_attachment_ids(message)):
                    locations.setdefault(attachment_id, set()).add(conversation.conversation_id)
        return locations

    def _detach_message_attachments(self, message: dict, ids: Iterable[str]) -> tuple[dict[str, AttachmentRecord], list[str]]:
        previous = {key: self._state.attachments[key] for key in ids
                    if key in self._state.attachments}
        locations = self._retained_attachment_locations(set(previous), excluding=message)
        orphaned = []
        for key, record in previous.items():
            if key not in locations:
                self._state.attachments.pop(key)
                orphaned.append(record.storage_key)
            elif record.conversation_id not in locations[key]:
                self._state.attachments[key] = replace(record, conversation_id=min(locations[key]))
        return previous, orphaned

    def commit_poll_update(self, conversation: ConversationRecord, message: dict) -> None:
        self._commit_poll_update(conversation, message)

    def commit_poll_vote(self, conversation: ConversationRecord, message: dict, voter: str,
                         previous_choices: list[int] | None) -> tuple[str, list[dict]]:
        return self._commit_poll_update(conversation, message, voter, previous_choices)

    def _commit_poll_update(self, conversation: ConversationRecord, message: dict,
                            voter_user_id: str = "", previous_choices: list[int] | None = None
                            ) -> tuple[str, list[dict]]:
        with self._membership_lock, self._delivery_lock:
            with self._state.persistence_guard():
                if (self._state.conversations.get(conversation.conversation_id) is not conversation
                        or not any(item is message for item in conversation.messages)
                        or message.get("deleted")):
                    raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
                references = poll_message_references(self._state.conversations.values(), message)
                snapshots = {
                    peer.conversation_id: (peer, peer.change_seq, list(peer.changes))
                    for peer, _item in references
                }
                record = poll_record_for_message(message, self._state.poll_records)
                creator = record.creator_user_id if record is not None else message["sender_user_id"]
                activity_reference = next(((peer, item) for peer, item in references
                                           if item["sender_user_id"] == creator), None)
                activity_message = activity_reference[1] if activity_reference is not None else None
                previous_activity = activity_message.get(ACTIVITY_KEY) if activity_message is not None else None
                for peer, item in references:
                    self._record_change(peer, kind="poll_updated", message_id=item["message_id"])
                if voter_user_id and activity_reference is not None:
                    activity_peer, activity_message = activity_reference
                    record_poll_vote(activity_message, voter_user_id, previous_choices,
                                     activity_peer.change_seq, self.notification_activity.now_ms())
                try:
                    self._state.save_runtime_state()
                except Exception:
                    for peer, sequence, changes in snapshots.values():
                        peer.change_seq, peer.changes = sequence, changes
                    if activity_message is not None:
                        if previous_activity is None:
                            activity_message.pop(ACTIVITY_KEY, None)
                        else:
                            activity_message[ACTIVITY_KEY] = previous_activity
                    if voter_user_id:
                        poll = message["poll"]
                        if previous_choices is None:
                            poll["votes"].pop(voter_user_id, None)
                        else:
                            poll["votes"][voter_user_id] = previous_choices
                        poll["revision"] -= 1
                    raise
            if (voter_user_id and activity_reference is not None
                    and activity_message.get(ACTIVITY_KEY) is not previous_activity):
                return self.notification_activity_updates(
                    activity_reference[0].conversation_id, activity_message["message_id"],
                    voter_user_id, "poll_vote")
            return "", []

    @staticmethod
    def _checklist_text(value: str, max_units: int) -> str:
        if (not isinstance(value, str) or not value.strip()
                or len(value.encode("utf-16-le", errors="surrogatepass")) > max_units * 2):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, f"Enter text of at most {max_units} characters.")
        return value.strip()

    @staticmethod
    def _checklist_descriptor(message: dict) -> ChecklistDescriptor | None:
        data = message.get("checklist")
        if not isinstance(data, dict) or message.get("deleted"):
            return None
        return ChecklistDescriptor(
            [ChecklistTask(**item) for item in data["tasks"]], data["allow_add"], data["allow_mark"], data["revision"],
        )

    def _checklist_message(self, conversation_id: str, message: dict) -> MessageDeliverPayload:
        return MessageDeliverPayload(
            conversation_id=conversation_id, message_id=message["message_id"],
                                             grouped_id=optional_media_group_id(message.get("grouped_id", "")),
            sender_user_id=message["sender_user_id"], text=message["text"], created_at_ms=message["created_at_ms"],
            silent=bool(message.get("silent")), scheduled=bool(message.get("scheduled")),
            scheduled_at_ms=message.get("scheduled_at_ms", 0), checklist=self._checklist_descriptor(message),
        )

    def create_checklist(self, conversation_id: str, actor: str, title: str, tasks: list[str],
                         allow_add: bool, allow_mark: bool, silent: bool, scheduled_at_ms: int) -> MessageDeliverPayload:
        if not isinstance(conversation_id, str) or not conversation_id:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        conversation = self.require_message_delivery(conversation_id, actor)
        if conversation.effective_peer_kind == "channel" or not self._state.account_features.get(actor, {}).get("premium", False):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Checklist creation requires Premium in this chat.")
        if (not isinstance(tasks, list) or not 1 <= len(tasks) <= 30
                or any(type(value) is not bool for value in (allow_add, allow_mark, silent))
                or type(scheduled_at_ms) is not int):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        timestamp = self._now_ms()
        if scheduled_at_ms != 0 and not timestamp < scheduled_at_ms <= 253_402_300_799_999:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a future time.")
        title = self._checklist_text(title, 32)
        task_list = [{"task_id": index, "text": self._checklist_text(text, 64)}
                     for index, text in enumerate(tasks, 1)]
        message = {
            "message_id": self._allocate_message_id(conversation), "sender_user_id": actor,
            "text": title, "created_at_ms": scheduled_at_ms or timestamp, "silent": silent,
            "scheduled": bool(scheduled_at_ms), "scheduled_at_ms": scheduled_at_ms,
            "checklist": {"tasks": task_list, "allow_add": allow_add, "allow_mark": allow_mark, "revision": 1},
        }
        self._commit_new_message(conversation, message, timestamp)
        return self._checklist_message(conversation_id, message)

    def checklist(self, conversation_id: str, message_id: str, actor: str, *,
                  revision: int = 0, task_id: int = 0, done: bool | None = None,
                  new_task: str = "", mutate: bool = False) -> MessageDeliverPayload:
        if not isinstance(conversation_id, str) or not isinstance(message_id, str) or not conversation_id or not message_id:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor)
            message = self._find_visible_message(conversation, message_id, actor)
            data = message.get("checklist")
            if not isinstance(data, dict) or message.get("deleted"):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            if not mutate:
                return self._checklist_message(conversation_id, message)
            if (type(revision) is not int or type(task_id) is not int or not isinstance(new_task, str)
                    or (done is None and task_id != 0)
                    or (done is not None and (type(done) is not bool or task_id < 1 or new_task))):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            if any(message.get(name) for name in (
                    "forwarded_from_conversation_id", "forwarded_from_message_id",
                    "forwarded_from_sender_user_id", "forwarded_from_name")):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED,
                                   "Forwarded checklists cannot be changed.")
            if revision != data["revision"]:
                raise ServiceError(ErrorCode.CHECKLIST_CONFLICT)
            author = actor == message["sender_user_id"]
            tasks = data["tasks"]
            if done is None:
                if not author and not data["allow_add"]:
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                if len(tasks) >= 30:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "The checklist already has 30 tasks.")
                tasks = tasks + [{"task_id": max(item["task_id"] for item in tasks) + 1,
                                  "text": self._checklist_text(new_task, 64)}]
            else:
                if not author and not data["allow_mark"]:
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                task = next((item for item in tasks if item["task_id"] == task_id), None)
                if task is None:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                if bool(task.get("done_at_ms")) == done:
                    return self._checklist_message(conversation_id, message)
                updated = {**task, "done_by": actor if done else "", "done_at_ms": self._now_ms() if done else 0}
                tasks = [updated if item is task else item for item in tasks]
            with self._save_message_mutation(conversation, message):
                message["checklist"] = {**data, "tasks": tasks, "revision": revision + 1}
                self._record_change(conversation, kind="checklist_updated", message_id=message_id)
            return self._checklist_message(conversation_id, message)

    @contextmanager
    def _reveal_history(self, conversation: ConversationRecord):
        previous = {}
        conversation_id = conversation.conversation_id
        for user_id in conversation.participant_user_ids:
            key = (user_id, conversation_id)
            view = self._state.history_views.get(key)
            if view is not None and view.hidden_from_list:
                previous[key] = view
                self._state.history_views[key] = replace(view, hidden_from_list=False)
        try:
            yield [key[0] for key in previous]
        except Exception:
            self._state.history_views.update(previous)
            raise

    def _publish_history_reopened(self, conversation: ConversationRecord, users) -> None:
        if self._on_history_reopened is not None:
            for user_id in users:
                self._on_history_reopened(user_id, self._descriptor(conversation, viewer_user_id=user_id))

    def service_command(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        command: str,
    ) -> MessageDeliverPayload:
        with self.message_mutation():
            return self._service_command_locked(
                conversation_id=conversation_id,
                sender_user_id=sender_user_id,
                command=command,
            )

    def _service_command_locked(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        command: str,
    ) -> MessageDeliverPayload:
        conversation = self._state.conversations.get(conversation_id)
        if conversation is None:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        if sender_user_id not in conversation.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        normalized = command.strip()
        if not normalized:
            raise ServiceError(ErrorCode.EMPTY_MESSAGE)
        replies = {
            "/start": "Telegram service is ready. Use /help to see available commands.",
            "/help": "Available commands: /start, /help, /security.",
            "/security": "Security alerts are enabled for login codes and account activity.",
        }
        reply_text = replies.get(
            normalized,
            f"Unknown service command: {normalized}. Use /help.",
        )
        now_ms = self._now_ms()
        user_message = {
            "message_id": self._allocate_message_id(conversation),
            "sender_user_id": sender_user_id,
            "text": normalized,
            "created_at_ms": now_ms,
        }
        service_message = {
            "message_id": self._allocate_message_id(conversation),
            "sender_user_id": "telegram",
            "text": reply_text,
            "created_at_ms": now_ms + 1,
            "reply_to_message_id": user_message["message_id"],
        }
        result = MessageDeliverPayload(
            conversation_id=conversation_id,
            message_id=str(service_message["message_id"]),
            sender_user_id="telegram",
            text=reply_text,
            created_at_ms=int(service_message["created_at_ms"]),
            reply_to_message_id=str(user_message["message_id"]),
        )
        previous_message_count = len(conversation.messages)
        previous_sequence = conversation.change_seq
        previous_changes = list(conversation.changes)
        try:
            conversation.messages.extend((user_message, service_message))
            for message in (user_message, service_message):
                self._record_change(
                    conversation,
                    kind="message_deliver",
                    message_id=str(message["message_id"]),
                    sender_user_id=message["sender_user_id"],
                    text=message["text"],
                    reply_to_message_id=str(message.get("reply_to_message_id", "")),
                )
            self._save_message_batch()
        except Exception as exc:
            del conversation.messages[previous_message_count:]
            conversation.change_seq = previous_sequence
            conversation.changes = previous_changes
            if isinstance(exc, ServiceError):
                raise
            raise ServiceError(
                ErrorCode.UNKNOWN, "Could not save the message. Try again."
            ) from None
        return result

    def _require_schedule_repeat(self, actor: str, value: object) -> int:
        period = validate_schedule_repeat_period(value)
        if period:
            with self._state.account_settings_lock:
                if self._state.account_features.get(actor, {}).get("premium") is not True:
                    raise ServiceError(ErrorCode.SCHEDULE_REPEAT_PREMIUM_REQUIRED)
        return period

    def _next_repeated_message(
        self, conversation: ConversationRecord, message: dict, now_ms: int
    ) -> dict | None:
        period = validate_schedule_repeat_period(message.get("schedule_repeat_period", 0))
        if not period:
            return None
        if any(
            message.get(key)
            for key in ("poll", "checklist", "contact_card", "call_action", "story_reply_to_id")
        ):
            raise ServiceError(
                ErrorCode.UNSUPPORTED_MESSAGE_TYPE, "Repeating this message type is unavailable."
            )
        with self._state.account_settings_lock:
            if (
                self._state.account_features.get(message["sender_user_id"], {}).get("premium")
                is not True
            ):
                return None
        due_at = now_ms + period * 1000
        if due_at > 253_402_300_799_999:
            return None
        # Copy content only. Each occurrence has independent delivery/expiry/operation state.
        content_fields = (
            "sender_user_id",
            "text",
            "silent",
            "reply_to_message_id",
            "formatting",
            "attachment_id",
            "document_media",
            "forwarded_from_conversation_id",
            "forwarded_from_message_id",
            "forwarded_from_sender_user_id",
            "forwarded_from_name",
        )
        result = {key: deepcopy(message[key]) for key in content_fields if key in message}
        result.update(
            message_id=self._allocate_message_id(conversation),
            created_at_ms=due_at,
            scheduled=True,
            scheduled_at_ms=due_at,
            schedule_repeat_period=period,
        )
        return result

    def _queue_repeated_message(
        self, conversation: ConversationRecord, message: dict | None
    ) -> None:
        if message is not None:
            heapq.heappush(
                self._scheduled,
                (
                    message["scheduled_at_ms"],
                    conversation.conversation_id,
                    message["message_id"],
                ),
            )

    def _notify_scheduled_queue_change(self, conversation_id: str, actor: str) -> None:
        if self._on_scheduled_queue_change is not None:
            try:
                self._on_scheduled_queue_change(conversation_id, actor)
            except Exception:
                # Notification failure must not turn a committed send into an apparent failed send.
                logging.getLogger(__name__).exception("Could not publish a scheduled queue change")

    def release_due_scheduled(self, *, now_ms: int | None = None) -> list[MessageDeliverPayload]:
        now = self._now_ms() if now_ms is None else int(now_ms)
        released: list[MessageDeliverPayload] = []
        deferred = []
        archive_updates = []
        reopened_views = []
        business_responses = []
        with self._membership_lock, self._delivery_lock:
            while self._scheduled and self._scheduled[0][0] <= now:
                due_at, conversation_id, message_id = heapq.heappop(self._scheduled)
                conversation = self._state.conversations.get(conversation_id)
                if conversation is None:
                    continue
                try:
                    message = self._find_message(conversation, message_id)
                except ServiceError:
                    continue
                if (not message.get("scheduled") or message.get("deleted")
                        or int(message.get("scheduled_at_ms", 0) or 0) != due_at):
                    continue
                try:
                    self.require_message_delivery(conversation_id, message["sender_user_id"])
                    event, updates, reopened, replies = self._deliver_scheduled_message(conversation, message, due_at, now)
                except ServiceError:
                    deferred.append((due_at, conversation_id, message_id))
                    continue
                released.append(event)
                archive_updates.extend(updates.items())
                reopened_views.append((conversation, reopened))
                business_responses.append((conversation, replies))
            for entry in deferred:
                heapq.heappush(self._scheduled, entry)
        if self._on_preference_change is not None:
            for user, value in archive_updates:
                self._on_preference_change(user, value)
        for conversation, reopened in reopened_views:
            self._publish_history_reopened(conversation, reopened)
        if self._on_scheduled_delivery is not None:
            for event in released:
                self._on_scheduled_delivery(event)
        for conversation, replies in business_responses:
            self._publish_business_responses(conversation, replies)
        return released

    def list_scheduled(self, conversation_id: str, actor: str) -> ScheduledMessagesResponsePayload:
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor)
            rows = sorted(
                (message for message in conversation.messages if message.get("scheduled")
                 and not message.get("deleted") and message["sender_user_id"] == actor),
                key=lambda message: int(message["scheduled_at_ms"]),
            )
            descriptor = self._descriptor(conversation, messages=rows, include_scheduled=True)
            return ScheduledMessagesResponsePayload(conversation_id, descriptor.messages, self._schedule_revision)

    def reschedule_message(
        self,
        conversation_id: str,
        message_id: str,
        actor: str,
        due_at: int,
        schedule_repeat_period: int | None = None,
    ) -> MessageDeliverPayload:
        now = self._now_ms()
        if type(due_at) is not int or not now < due_at <= 253_402_300_799_999:
            raise ServiceError(
                ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose a future time for this message."
            )
        with self._membership_lock, self._delivery_lock:
            conversation = self.require_post_management(conversation_id, actor)
            message = self._require_owned_schedule(conversation, message_id, actor)
            old_due = message["scheduled_at_ms"]
            old_period = validate_schedule_repeat_period(message.get("schedule_repeat_period", 0))
            period = (
                old_period
                if schedule_repeat_period is None
                else self._require_schedule_repeat(actor, schedule_repeat_period)
            )
            if old_due != due_at or old_period != period:
                with self._save_message_mutation(conversation, message):
                    message.update(scheduled_at_ms=due_at, created_at_ms=due_at)
                    if schedule_repeat_period is not None or "schedule_repeat_period" in message:
                        message["schedule_repeat_period"] = period
                self._schedule_revision += 1
                if old_due != due_at:
                    heapq.heappush(self._scheduled, (due_at, conversation_id, message_id))
            filename, mime, size = self._attachment_meta(message)
            return MessageDeliverPayload(
                conversation_id=conversation_id,
                message_id=message_id,
                sender_user_id=actor,
                text=message["text"],
                created_at_ms=due_at,
                reply_to_message_id=str(message.get("reply_to_message_id", "")),
                silent=bool(message.get("silent")),
                scheduled_at_ms=due_at,
                scheduled=True,
                schedule_repeat_period=period,
                formatting=message.get("formatting"),
                checklist=self._checklist_descriptor(message),
                document_media=message.get("document_media"),
                attachment_id=str(message.get("attachment_id", "")),
                filename=filename,
                mime_type=mime,
                size_bytes=size,
            )

    def send_scheduled_now(self, conversation_id: str, message_id: str, actor: str) -> MessageDeliverPayload:
        with self._membership_lock, self._delivery_lock:
            conversation = self.require_message_delivery(conversation_id, actor)
            message = self._require_owned_schedule(conversation, message_id, actor)
            now = self._now_ms()
            delivery, changes, reopened, replies = self._deliver_scheduled_message(conversation, message, now, now)
        if self._on_preference_change is not None:
            for user, value in changes.items():
                self._on_preference_change(user, value)
        self._publish_history_reopened(conversation, reopened)
        if self._on_scheduled_delivery is not None:
            self._on_scheduled_delivery(delivery)
        self._publish_business_responses(conversation, replies)
        return delivery

    def _require_owned_schedule(self, conversation: ConversationRecord, message_id: str, actor: str) -> dict:
        message = self._find_visible_message(conversation, message_id, actor, allow_schedule=True)
        if not message.get("scheduled") or message.get("deleted"):
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
        return message

    def _deliver_scheduled_message(
        self, conversation: ConversationRecord, message: dict, due_at: int, now: int
    ) -> tuple[MessageDeliverPayload, dict, list[str], list[dict]]:
        with self.message_mutation():
            self.message_privacy.require_delivery(conversation, message["sender_user_id"])
            self._require_voice_delivery(conversation, message)
            self._require_group_send(conversation, message, now)
            replies, reply_attachments = self._business_responses(conversation, message["sender_user_id"], now)
            with self._staged_attachments(tuple(reply_attachments)):
                preferences = (
                    self._archive_service.incoming_message(
                        conversation,
                        message["sender_user_id"],
                        first=not any(not item.get("scheduled") for item in conversation.messages),
                        now_ms=now,
                    )
                    if self._archive_service is not None
                    else nullcontext({})
                )
                timestamp = due_at if due_at > 0 else now
                next_scheduled = self._next_repeated_message(conversation, message, now)
                try:
                    with preferences as changes, self._reveal_history(conversation) as reopened, self._state.persistence_guard():
                        previous = dict(message)
                        message.update(scheduled=False, scheduled_at_ms=0, created_at_ms=timestamp)
                        initialize_media_read(message)
                        for delivered in (message, *replies):
                            initialize_mentions(
                                conversation, delivered, self._state.users,
                                self._visible_history(conversation, delivered["sender_user_id"]),
                            )
                        if "schedule_repeat_period" in message:
                            message["schedule_repeat_period"] = 0
                        if conversation.auto_delete_seconds:
                            message["expires_at_ms"] = now + conversation.auto_delete_seconds * 1000
                            for reply in replies:
                                reply["expires_at_ms"] = message["expires_at_ms"]
                        sequence, prior_changes = conversation.change_seq, list(conversation.changes)
                        previous_length = len(conversation.messages)
                        conversation.messages.extend(replies)
                        if next_scheduled is not None:
                            conversation.messages.append(next_scheduled)
                        try:
                            # Queued attachments become observable only at publication.
                            # Keep their event references in the same guarded save.
                            attachments = [item for item in (message, *replies)
                                           if self.is_business_photo(item) or self.is_business_file(item)
                                           or self.is_business_voice(item) or self.is_business_music(item)
                                           or self.is_business_video(item)
                                           or self.is_business_video_note(item)
                                           or self.is_business_animation(item) or self.is_business_sticker(item)]
                            with (self._stage_business_bot_messages(conversation, attachments)
                                  if attachments and self._stage_business_bot_messages is not None else nullcontext()):
                                self._record_change(
                                    conversation,
                                    kind="message_deliver",
                                    message_id=message["message_id"],
                                    sender_user_id=message["sender_user_id"],
                                    text=message["text"],
                                    reply_to_message_id=str(message.get("reply_to_message_id", "")),
                                    silent=bool(message.get("silent")),
                                )
                                self._save_message_batch()
                            self._queue_expiration(conversation, message)
                            for reply in replies:
                                self._queue_expiration(conversation, reply)
                            self._schedule_revision += 1
                            self._queue_repeated_message(conversation, next_scheduled)
                        except Exception:
                            message.clear()
                            message.update(previous)
                            del conversation.messages[previous_length:]
                            conversation.change_seq, conversation.changes = sequence, prior_changes
                            raise
                except Exception:
                    raise ServiceError(
                        ErrorCode.UNKNOWN, "Could not release the scheduled message."
                    ) from None
                filename, mime, size = self._attachment_meta(message)
                return (
                    MessageDeliverPayload(
                        conversation_id=conversation.conversation_id,
                        message_id=message["message_id"],
                        grouped_id=optional_media_group_id(message.get("grouped_id", "")),
                        sender_user_id=message["sender_user_id"],
                        text=message["text"],
                        created_at_ms=timestamp,
                        reply_to_message_id=str(message.get("reply_to_message_id", "")),
                        silent=bool(message.get("silent")),
                        formatting=message.get("formatting"),
                        document_media=message.get("document_media"),
                        media_unread=media_unread(conversation, message, message["sender_user_id"]),
                        checklist=self._checklist_descriptor(message),
                        attachment_id=str(message.get("attachment_id", "")),
                        filename=filename,
                        mime_type=mime,
                        size_bytes=size,
                    ),
                    changes,
                    reopened,
                    replies,
                )

    # ---- chunked upload (M88) ----

    def _upload_now_seconds(self) -> float:
        return self.uploads.now_seconds()

    def _owned_upload(self, upload_id: str, user_id: str, request_id: str) -> _UploadSession:
        session = self.uploads.owned(upload_id, user_id, request_id, purpose="chat",
                                     now_seconds=self._upload_now_seconds())
        assert isinstance(session, _UploadSession)
        return session

    def init_photo_album_upload(self, *, conversation_id: str, user_id: str, request_id: str,
                                files: list[dict], options: dict | None = None) -> tuple[str, int]:
        return self._init_album_upload(conversation_id, user_id, request_id, files, options, media_album=False)

    def init_media_album_upload(self, *, conversation_id: str, user_id: str, request_id: str,
                                files: list[dict], options: dict | None = None) -> tuple[str, int]:
        return self._init_album_upload(conversation_id, user_id, request_id, files, options, media_album=True)

    def _init_album_upload(self, conversation_id: str, user_id: str, request_id: str,
                           files: list[dict], options: dict | None, *, media_album: bool) -> tuple[str, int]:
        if (not isinstance(conversation_id, str) or not validate_send_request_id(request_id)
                or not isinstance(files, list) or not 2 <= len(files) <= MEDIA_GROUP_MAX_ITEMS):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        options = {} if options is None else options
        if (not isinstance(options, dict)
                or set(options) - {"silent", "reply_to_message_id", "clear_draft", "scheduled_at_ms"}
                or type(options.get("silent", False)) is not bool
                or options.get("clear_draft", False) is not False
                or type(options.get("scheduled_at_ms", 0)) is not int
                or not 0 <= options.get("scheduled_at_ms", 0) <= 253_402_300_799_999
                or not isinstance(options.get("reply_to_message_id", ""), str)):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        normalized_options = {"silent": options.get("silent", False),
                              "reply_to_message_id": options.get("reply_to_message_id", ""),
                              "clear_draft": False}
        scheduled_at = options.get("scheduled_at_ms", 0)
        if scheduled_at:
            normalized_options["scheduled_at_ms"] = scheduled_at
        parts = []
        video_count = 0
        for item in files:
            allowed = {"filename", "mime_type", "size_bytes", "text", "formatting"}
            if media_album:
                allowed.add("document_media")
            if (not isinstance(item, dict)
                    or set(item) - allowed
                    or {"filename", "mime_type", "size_bytes"} - set(item)):
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            if media_album and item["mime_type"] == "video/mp4":
                name, size = item["filename"], item["size_bytes"]
                if (not isinstance(name, str) or not name.strip() or len(name) > 255
                        or any(character in name for character in ("\0", "/", "\\"))
                        or type(size) is not int or size <= 0):
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                try:
                    name.encode("utf-8")
                except UnicodeError:
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from None
                document = validate_document_media(item.get("document_media"), "video/mp4")
                if (document["kind"] != "regular" or not document["width"]
                        or not document["height"] or not document["duration_ms"]):
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                item = {**item, "document_media": document}
                video_count += 1
            else:
                validate_photo_metadata(item["filename"], item["mime_type"], item["size_bytes"])
                if media_album and item.get("document_media") is not None:
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                if media_album:
                    item = {key: value for key, value in item.items() if key != "document_media"}
            text = item.get("text", "")
            if (not isinstance(text, str) or len(text) > 4096
                    or any(0xD800 <= ord(character) <= 0xDFFF for character in text)):
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            formatting = item.get("formatting")
            if formatting is None:
                formatting = {"spans": [], "blocks": []}
            parts.append({**item, "text": text, "formatting": message_formatting(text, formatting)})
        if media_album and not video_count:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        with self.message_mutation():
            conversation = self.require_message_delivery(conversation_id, user_id)
            if (scheduled_at and scheduled_at <= self._now_ms()
                    and (user_id, request_id) not in self._state.message_send_receipts):
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            if (normalized_options["reply_to_message_id"]
                    and (user_id, request_id) not in self._state.message_send_receipts
                    and self._find_visible_message(
                        conversation, normalized_options["reply_to_message_id"], user_id,
                    ).get("deleted")):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            return self.uploads.create(_PhotoAlbumUpload(
                user_id, conversation_id, request_id, parts, normalized_options, media_album=media_album,
            ), now_seconds=self._upload_now_seconds())

    def complete_photo_album_upload(self, *, upload_id: str, user_id: str,
                                    request_id: str) -> tuple[str, list[str], list[MessageDeliverPayload], bool]:
        return self._complete_album_upload(upload_id, user_id, request_id, media_album=False)

    def complete_media_album_upload(self, *, upload_id: str, user_id: str,
                                    request_id: str) -> tuple[str, list[str], list[MessageDeliverPayload], bool]:
        return self._complete_album_upload(upload_id, user_id, request_id, media_album=True)

    def _complete_album_upload(self, upload_id: str, user_id: str, request_id: str,
                               *, media_album: bool) -> tuple[str, list[str], list[MessageDeliverPayload], bool]:
        if not validate_send_request_id(request_id):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        with (self.message_mutation(), self.uploads.completing(
                upload_id, user_id, request_id, purpose="chat_media_album" if media_album else "chat_photo_album",
                now_seconds=self._upload_now_seconds()) as session):
            assert isinstance(session, _PhotoAlbumUpload)
            assert session.media_album == media_album
            conversation = self.require_message_delivery(session.conversation_id, user_id)
            if len(session.buffer) != session.total_size_bytes:
                raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
            contents = []
            offset = 0
            for part in session.parts:
                body = bytes(session.buffer[offset:offset + part["size_bytes"]])
                if part["mime_type"] == "image/png":
                    validate_photo_contents(body)
                contents.append(body)
                offset += part["size_bytes"]
            fingerprint = intent_fingerprint({
                "kind": "chat_media_album" if media_album else "chat_photo_album",
                "conversation_id": session.conversation_id,
                "options": session.options,
                "files": [{**part, "sha256": hashlib.sha256(body).hexdigest()}
                          for part, body in zip(session.parts, contents)],
            })
            previous = self._state.message_send_receipts.get((user_id, request_id))
            if previous is not None:
                if (previous.conversation_id != session.conversation_id
                        or previous.fingerprint != fingerprint or not previous.message_ids):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                       "This message operation was already used for different content.")
                messages = []
                for identifier in previous.message_ids:
                    try:
                        message = self._find_visible_message(
                            conversation, identifier, user_id,
                            allow_schedule=bool(session.options.get("scheduled_at_ms", 0)),
                        )
                    except ServiceError as error:
                        if error.code != ErrorCode.UNKNOWN_MESSAGE:
                            raise
                        continue
                    if (message.get("sender_user_id") != user_id
                            or message.get("send_request_id") != request_id):
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                           "The stored album identity does not match this operation.")
                    if not message.get("deleted"):
                        messages.append(self._message_delivery(session.conversation_id, message))
                return session.conversation_id, list(previous.message_ids), messages, True
            reply = session.options["reply_to_message_id"]
            if reply and self._find_visible_message(conversation, reply, user_id).get("deleted"):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            now = self._now_ms()
            scheduled_at = session.options.get("scheduled_at_ms", 0)
            scheduled = scheduled_at > now
            group_id = optional_media_group_id(new_media_group_id())
            if not group_id or any(message.get("grouped_id") == group_id for message in conversation.messages):
                raise ServiceError(ErrorCode.UNKNOWN, "The photo group could not be created.")
            messages = []
            attachments = []
            pending_blob = ""
            sequence = self._message_commit_sequence
            try:
                for part, body in zip(session.parts, contents):
                    attachment_id = "att_" + secrets.token_hex(16)
                    pending_blob = attachment_id + ".bin"
                    storage_key = self._attachment_store.put(attachment_id, body)
                    attachments.append(AttachmentRecord(
                        attachment_id=attachment_id, conversation_id=session.conversation_id,
                        uploader_user_id=user_id, filename=part["filename"], mime_type=part["mime_type"],
                        size_bytes=len(body), storage_key=storage_key,
                        content_b64="" if storage_key else base64.b64encode(body).decode("ascii"),
                    ))
                    pending_blob = ""
                    messages.append({
                        "message_id": self._allocate_message_id(conversation), "sender_user_id": user_id,
                        "text": part["text"], "formatting": part["formatting"],
                        "created_at_ms": scheduled_at if scheduled else now,
                        "scheduled_at_ms": scheduled_at if scheduled else 0, "scheduled": scheduled,
                        "attachment_id": attachment_id, "grouped_id": group_id,
                        "silent": session.options["silent"], "reply_to_message_id": reply,
                        "send_request_id": request_id,
                    })
                    if "document_media" in part:
                        messages[-1]["document_media"] = deepcopy(part["document_media"])
                identifiers = tuple(message["message_id"] for message in messages)
                receipt = MessageSendReceipt(
                    user_id, request_id, session.conversation_id, identifiers[0], fingerprint, identifiers,
                )
                self._commit_attachment_message(
                    conversation, messages[0], attachments[0], now_ms=now,
                    additional=tuple(attachments[1:]), additional_messages=tuple(messages[1:]),
                    send_receipt=receipt,
                )
            except Exception as error:
                if self._message_commit_sequence == sequence:
                    self._discard_attachment_blob(pending_blob)
                    for attachment in attachments:
                        self._discard_attachment_blob(attachment.storage_key)
                if isinstance(error, OSError):
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the album.") from None
                raise
            return (session.conversation_id, list(identifiers),
                    [self._message_delivery(session.conversation_id, message) for message in messages], False)

    def init_upload(
        self,
        *,
        conversation_id: str,
        user_id: str,
        filename: str,
        mime_type: str,
        total_size_bytes: int,
        options: dict | None = None,
        draft_before_send: DraftRecord | None = None,
        request_id: str = "",
    ) -> tuple[str, int]:
        if not isinstance(conversation_id, str) or not isinstance(mime_type, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        request_id = validate_send_request_id(request_id)
        with self._membership_lock, self._delivery_lock:
            previous = self._state.message_send_receipts.get((user_id, request_id)) if request_id else None
            conversation = (self._require_participant(conversation_id, user_id) if previous
                            else self.require_message_delivery(conversation_id, user_id))
            if not isinstance(filename, str) or not filename.strip():
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            if options is not None:
                keys = {
                    "silent",
                    "scheduled_at_ms",
                    "reply_to_message_id",
                    "formatting",
                    "document_media",
                    "schedule_repeat_period",
                    "clear_draft",
                }
                if not isinstance(options, dict) or any(key not in keys for key in options):
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                scheduled = options.get("scheduled_at_ms", 0)
                reply = options.get("reply_to_message_id", "")
                if (
                    type(options.get("silent", False)) is not bool
                    or type(options.get("clear_draft", False)) is not bool
                    or type(scheduled) is not int
                    or scheduled < 0 or scheduled > 253_402_300_799_999
                    or (scheduled != 0 and not previous and scheduled <= self._now_ms())
                    or not isinstance(reply, str)
                ):
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                if request_id and options.get("clear_draft", False):
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD,
                                       "Reliable media sends must preserve the cloud draft.")
                period = validate_schedule_repeat_period(options.get("schedule_repeat_period", 0))
                if not previous:
                    self._require_schedule_repeat(user_id, period)
                if reply and not previous and self._find_visible_message(conversation, reply, user_id).get(
                    "deleted"
                ):
                    raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
                if "document_media" in options:
                    options = {
                        **options,
                        "document_media": validate_document_media(
                            options["document_media"], mime_type
                        ),
                    }
            upload = _UploadSession(
                user_id=user_id,
                conversation_id=conversation_id,
                filename=filename,
                mime_type=mime_type or "application/octet-stream",
                total_size_bytes=total_size_bytes,
                options=options,
                draft_before_send=draft_before_send,
                request_id=request_id,
            )
            return self.uploads.create(upload, now_seconds=self._upload_now_seconds())

    def upload_draft_to_clear(self, upload_id: str, user_id: str) -> DraftRecord | None:
        with self._membership_lock, self._delivery_lock:
            session = self._owned_upload(upload_id, user_id, "")
            # Keep the init-time identity: a newer draft, even identical text,
            # must not be consumed by an older upload completing later.
            return session.draft_to_clear

    def accept_upload_chunk(
        self,
        *,
        upload_id: str,
        user_id: str,
        sequence: int,
        content_b64: str,
        request_id: str = "",
    ) -> int:
        with self._membership_lock, self._delivery_lock:
            return self.uploads.accept(upload_id, user_id, request_id, sequence, content_b64,
                                       now_seconds=self._upload_now_seconds())

    def complete_upload(
        self, *, upload_id: str, user_id: str, caption: str,
    ) -> MessageDeliverPayload:
        delivery, _ = self._complete_upload(upload_id, user_id, caption, "")
        return delivery

    def complete_upload_once(
        self, *, upload_id: str, user_id: str, caption: str, request_id: str,
    ) -> tuple[MessageDeliverPayload, bool]:
        if not validate_send_request_id(request_id):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        return self._complete_upload(upload_id, user_id, caption, request_id)

    def _complete_upload(
        self, upload_id: str, user_id: str, caption: str, request_id: str,
    ) -> tuple[MessageDeliverPayload, bool]:
        with (self._membership_lock, self._delivery_lock,
              self.uploads.completing(upload_id, user_id, request_id, purpose="chat",
                                      now_seconds=self._upload_now_seconds()) as session):
            assert isinstance(session, _UploadSession)
            return self._complete_upload_locked(session, caption)

    def _complete_upload_locked(
        self, session: _UploadSession, caption: str
    ) -> tuple[MessageDeliverPayload, bool]:
        user_id = session.user_id
        if len(session.buffer) != session.total_size_bytes:
            raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)

        if not isinstance(caption, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        formatting = message_formatting(caption, session.options.get("formatting"))
        previous = (self._state.message_send_receipts.get((user_id, session.request_id))
                    if session.request_id else None)
        conversation = (self._require_participant(session.conversation_id, user_id) if previous
                        else self.require_message_delivery(session.conversation_id, user_id))
        decoded = bytes(session.buffer)
        fingerprint = media_intent_fingerprint(
            session.conversation_id, session.filename, session.mime_type,
            decoded, caption, session.options, formatting,
        ) if session.request_id else ""
        if previous:
            message = self._receipt_message(
                previous, conversation, user_id, session.request_id, fingerprint,
                allow_schedule=True,
            )
            if not message.get("attachment_id") or message["attachment_id"] not in self._state.attachments:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            return self._message_delivery(session.conversation_id, message), True
        now = self._now_ms()
        scheduled_at = session.options.get("scheduled_at_ms", 0)
        period = self._require_schedule_repeat(
            user_id, session.options.get("schedule_repeat_period", 0)
        )
        scheduled = scheduled_at > now
        reply = session.options.get("reply_to_message_id", "")
        if reply and self._find_visible_message(conversation, reply, user_id).get("deleted"):
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)

        # Same persistence path as the small-file send_attachment_message:
        # write through the blob store when it has a backing root, otherwise
        # keep the bytes inline so fetch_attachment can still serve them.
        attachment_id = "att_" + secrets.token_hex(16)
        try:
            storage_key = self._attachment_store.put(attachment_id, decoded)
        except OSError:
            try:
                self._attachment_store.discard(f"{attachment_id}.bin")
            except OSError:
                pass
            raise ServiceError(ErrorCode.UNKNOWN, "Could not save the attachment.") from None
        inline_b64 = "" if storage_key else base64.b64encode(decoded).decode("ascii")
        attachment = AttachmentRecord(
            attachment_id=attachment_id,
            conversation_id=session.conversation_id,
            uploader_user_id=user_id,
            filename=session.filename,
            mime_type=session.mime_type,
            size_bytes=session.total_size_bytes,
            content_b64=inline_b64,
            storage_key=storage_key,
        )
        message_id = self._allocate_message_id(conversation)
        message = {
            "message_id": message_id,
            "sender_user_id": user_id,
            "text": caption,
            "attachment_id": attachment_id,
            "created_at_ms": scheduled_at if scheduled else now,
            "scheduled_at_ms": scheduled_at if scheduled else 0,
            "scheduled": scheduled,
            "silent": session.options.get("silent", False),
            "reply_to_message_id": reply,
            "formatting": formatting,
        }
        document_media = session.options.get("document_media")
        if period:
            message["schedule_repeat_period"] = period
        if document_media is not None:
            message["document_media"] = document_media
        receipt = None
        if session.request_id:
            message["send_request_id"] = session.request_id
            receipt = MessageSendReceipt(
                user_id, session.request_id, session.conversation_id, message_id, fingerprint,
            )
        self._commit_attachment_message(conversation, message, attachment, send_receipt=receipt)
        return self._message_delivery(session.conversation_id, message), False

    def send_attachment_message(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        caption: str,
        filename: str,
        mime_type: str,
        content_b64: str,
        declared_size_bytes: int,
    ) -> MessageDeliverPayload:
        conversation = self.require_message_delivery(conversation_id, sender_user_id)
        if not filename.strip():
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if declared_size_bytes < 0 or declared_size_bytes > MAX_ATTACHMENT_SIZE_BYTES:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
        if not content_b64:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        try:
            decoded = base64.b64decode(content_b64, validate=True)
        except (binascii.Error, ValueError) as exc:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from exc
        if len(decoded) != declared_size_bytes:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if len(decoded) > MAX_ATTACHMENT_SIZE_BYTES:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)

        attachment_id = "att_" + secrets.token_hex(16)
        storage_key = self._attachment_store.put(attachment_id, decoded)
        attachment = AttachmentRecord(
            attachment_id=attachment_id,
            conversation_id=conversation_id,
            uploader_user_id=sender_user_id,
            filename=filename,
            mime_type=mime_type or "application/octet-stream",
            size_bytes=declared_size_bytes,
            content_b64="" if storage_key else content_b64,
            storage_key=storage_key,
        )

        message_id = self._allocate_message_id(conversation)
        message = {
            "message_id": message_id,
            "sender_user_id": sender_user_id,
            "text": caption,
            "attachment_id": attachment_id,
            "created_at_ms": self._now_ms(),
        }
        self._commit_attachment_message(conversation, message, attachment)

        return MessageDeliverPayload(
            conversation_id=conversation_id,
            message_id=message_id,
            sender_user_id=sender_user_id,
            text=caption,
            created_at_ms=int(message["created_at_ms"]),
            attachment_id=attachment_id,
            filename=filename,
            mime_type=mime_type or "application/octet-stream",
            size_bytes=declared_size_bytes,
        )

    def _commit_attachment_message(self, conversation: ConversationRecord, message: dict,
                                   attachment: AttachmentRecord, *, now_ms: int | None = None,
                                   additional: tuple[AttachmentRecord, ...] = (),
                                   additional_messages: tuple[dict, ...] = (),
                                   send_receipt: MessageSendReceipt | None = None) -> None:
        attachments = (attachment, *additional)
        with self.message_mutation(), self._staged_attachments(attachments):
            timestamp = self._now_ms() if now_ms is None else now_ms
            if additional_messages:
                self._commit_new_messages(
                    conversation, [message, *additional_messages], timestamp,
                    send_receipt=send_receipt,
                )
            else:
                self._commit_new_message(conversation, message, timestamp, send_receipt=send_receipt)

    @contextmanager
    def _staged_attachments(self, attachments: tuple[AttachmentRecord, ...]) -> Iterator[None]:
        # Callers hold the message/persistence guards through staging and rollback.
        sequence = self._message_commit_sequence
        self._state.attachments.update((record.attachment_id, record) for record in attachments)
        try:
            yield
        except Exception:
            # A later notification error cannot discard already committed bytes.
            if self._message_commit_sequence == sequence:
                for record in attachments:
                    self._state.attachments.pop(record.attachment_id, None)
                    self._discard_attachment_blob(record.storage_key)
            raise

    def _save_message_batch(self) -> None:
        self._state.save_runtime_state()
        self._message_commit_sequence += 1

    def fetch_attachment(
        self, *, attachment_id: str, requester_user_id: str
    ) -> AttachmentFetchResponsePayload:
        with self._membership_lock:
            photo = self._state.avatar_blobs.get(attachment_id)
            if photo is not None:
                if photo.conversation_id:
                    channel = self._state.conversations.get(photo.conversation_id)
                    public_avatar = bool(
                        channel and channel.effective_peer_kind == "channel" and channel.channel_username
                        and channel.avatar_attachment_id == attachment_id
                    )
                    if not public_avatar:
                        self._require_participant(photo.conversation_id, requester_user_id)
                elif self.profile_photo_for(photo.user_id or "", requester_user_id) != attachment_id:
                    own = photo.user_id == requester_user_id
                    history = self._state.users[requester_user_id].profile_photos if own else []
                    if not own or (self._public_profile_photo(requester_user_id) != attachment_id
                                   and attachment_id not in history):
                        raise ServiceError(ErrorCode.ATTACHMENT_ACCESS_DENIED)
                return AttachmentFetchResponsePayload(
                    attachment_id=attachment_id, conversation_id=photo.conversation_id or "", uploader_user_id=photo.user_id or "",
                    filename="avatar.png", mime_type="image/png", size_bytes=len(base64.b64decode(photo.content_b64)),
                    content_b64=photo.content_b64,
                )
        attachment = self._attachment_for_viewer(attachment_id, requester_user_id)
        content_b64 = attachment.content_b64
        if attachment.storage_key:
            content_b64 = base64.b64encode(
                self._attachment_store.get(attachment.storage_key)
            ).decode("ascii")
        return AttachmentFetchResponsePayload(
            attachment_id=attachment.attachment_id,
            conversation_id=attachment.conversation_id,
            uploader_user_id=attachment.uploader_user_id,
            filename=attachment.filename,
            mime_type=attachment.mime_type,
            size_bytes=attachment.size_bytes,
            content_b64=content_b64,
        )

    def _attachment_for_viewer(self, attachment_id: str, requester_user_id: str) -> AttachmentRecord:
        attachment = self._state.attachments.get(attachment_id)
        if attachment is None:
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
        conversation = self._state.conversations.get(attachment.conversation_id)
        def allows(peer: ConversationRecord) -> bool:
            if requester_user_id not in peer.participant_user_ids:
                return False
            hidden = self.hidden_message_ids(peer.conversation_id, requester_user_id)
            return any(attachment_id in message_attachment_ids(entry) and not entry.get("deleted")
                       and entry["message_id"] not in hidden
                       and (not entry.get("scheduled") or entry.get("sender_user_id") == requester_user_id)
                       and (attachment_id != entry.get("poll", {}).get("explanation_photo_id")
                            or PollsService.reveals_feedback(entry, requester_user_id,
                                creator_user_id=(self._state.poll_records[entry["poll_id"]].creator_user_id
                                    if entry.get("poll_id") in self._state.poll_records else entry["sender_user_id"])))
                       for entry in peer.messages)

        if not (conversation and allows(conversation)) and not any(
                allows(peer) for peer in self._state.conversations.copy().values() if peer is not conversation):
            raise ServiceError(ErrorCode.ATTACHMENT_ACCESS_DENIED)
        return attachment

    def fetch_attachment_chunk(
        self, *, attachment_id: str, requester_user_id: str,
        offset_bytes: int, limit_bytes: int = MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES,
    ) -> AttachmentFetchChunkResponsePayload:
        if (not isinstance(attachment_id, str) or not attachment_id
                or type(offset_bytes) is not int or offset_bytes < 0
                or type(limit_bytes) is not int
                or not 1 <= limit_bytes <= MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        # Ordinary uploaded message blobs have immutable, freshly allocated IDs.
        # Every bounded request rechecks current membership and history visibility.
        with self._membership_lock, self._delivery_lock:
            attachment = self._attachment_for_viewer(attachment_id, requester_user_id)
            if type(attachment.size_bytes) is not int or attachment.size_bytes < 0:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            if offset_bytes > attachment.size_bytes:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            expected = min(limit_bytes, attachment.size_bytes - offset_bytes)
            try:
                contents = self._attachment_store.read_range(
                    key=attachment.storage_key, content_b64=attachment.content_b64,
                    size_bytes=attachment.size_bytes, offset=offset_bytes, length=expected,
                )
            except (OSError, ValueError):
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT) from None
            return AttachmentFetchChunkResponsePayload(
                attachment_id=attachment.attachment_id, conversation_id=attachment.conversation_id,
                uploader_user_id=attachment.uploader_user_id, filename=attachment.filename,
                mime_type=attachment.mime_type, size_bytes=attachment.size_bytes,
                offset_bytes=offset_bytes, complete=offset_bytes + expected == attachment.size_bytes,
                content_b64=base64.b64encode(contents).decode("ascii"),
            )

    def profile_photo_for(self, owner: str, viewer: str) -> str:
        if not isinstance(viewer, str):
            return ""
        account = self._state.users.get(owner)
        if account is None:
            return ""
        if owner == viewer:
            return account.avatar_attachment_id
        if self._blocks_profile_pair(owner, viewer):
            return ""
        photo = self._state.avatar_blobs.get(account.avatar_attachment_id)
        if photo is not None and photo.user_id == owner and not photo.conversation_id and self.profile_photo_privacy.shares(owner, viewer):
            return photo.photo_id
        return self._public_profile_photo(owner)

    def _public_profile_photo(self, owner: str) -> str:
        photo_id = self.profile_photo_privacy.get(owner)["public_avatar_attachment_id"]
        photo = self._state.avatar_blobs.get(photo_id)
        return photo_id if photo is not None and photo.user_id == owner and not photo.conversation_id else ""

    def profile_bio_for(self, owner: str, viewer: str) -> str:
        account = self._state.users.get(owner)
        if account is None or not account.bio or not isinstance(viewer, str):
            return ""
        return account.bio if self._share_profile_field(owner, viewer, self.profile_bio_privacy) else ""

    def _share_profile_field(self, owner: str, viewer: str, privacy: PeoplePrivacy) -> bool:
        return owner == viewer or (not self._blocks_profile_pair(owner, viewer) and privacy.shares(owner, viewer))

    def _blocks_profile_pair(self, owner: str, viewer: str) -> bool:
        return any(entry.target_user_id == other
                   for user, other in ((owner, viewer), (viewer, owner))
                   for entry in self._state.blocked_users.get(user, ()))

    def update_profile_photo_privacy(self, actor: str, request: object) -> tuple[dict, bool]:
        if not isinstance(request, dict) or "public_photo_content_b64" not in request:
            return self.profile_photo_privacy.update(actor, request)
        content = request["public_photo_content_b64"]
        self._validate_avatar_image(content)
        with (
            self._membership_lock,
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            previous = self.profile_photo_privacy.get(actor)["public_avatar_attachment_id"]
            replacement = "photo_" + secrets.token_hex(16) if content else ""
            previous_blob = self._remove_bound_avatar(previous, actor, None)
            if replacement:
                self._state.avatar_blobs[replacement] = AvatarBlobRecord(replacement, actor, None, content)
            try:
                return self.profile_photo_privacy.update(actor, request, public_photo_id=replacement)
            except Exception:
                self._state.avatar_blobs.pop(replacement, None)
                if previous_blob is not None:
                    self._state.avatar_blobs[previous] = previous_blob
                raise

    def _require_avatar_attachment(self, attachment_id: str, actor: str, conversation_id: str | None = None) -> None:
        if not isinstance(attachment_id, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if not attachment_id:
            return
        attachment = self._state.attachments.get(attachment_id)
        if attachment is None or attachment.uploader_user_id != actor:
            raise ServiceError(ErrorCode.ATTACHMENT_ACCESS_DENIED)
        if conversation_id is not None and attachment.conversation_id != conversation_id:
            raise ServiceError(ErrorCode.ATTACHMENT_ACCESS_DENIED)
        self._require_participant(attachment.conversation_id, actor)
        if not isinstance(attachment.mime_type, str) or not attachment.mime_type.startswith("image/") or attachment.size_bytes <= 0:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)

    def _remove_bound_avatar(self, photo_id: str, user_id: str | None, conversation_id: str | None) -> AvatarBlobRecord | None:
        photo = self._state.avatar_blobs.get(photo_id)
        if photo is None or photo.user_id != user_id or photo.conversation_id != conversation_id:
            return None
        return self._state.avatar_blobs.pop(photo_id)

    @staticmethod
    def _can_use_personal_channel(channel: ConversationRecord | None, actor: str) -> bool:
        return bool(channel and channel.effective_peer_kind == "channel" and channel.channel_username
                    and actor in channel.participant_user_ids
                    and channel.roles.get(actor) in ("owner", "admin"))

    def _personal_channel_choices(self, actor: str) -> list[ConversationRecord]:
        return sorted(
            (channel for channel in self._state.conversations.values()
             if self._can_use_personal_channel(channel, actor)),
            key=lambda channel: (channel.title.casefold(), channel.conversation_id),
        )

    def _personal_channel_descriptor(self, channel: ConversationRecord, actor: str) -> PersonalChannelDescriptor:
        hidden = self.hidden_message_ids(channel.conversation_id, actor)
        now_ms = self._now_ms()
        latest = next((message for message in reversed(channel.messages)
                       if not message.get("deleted") and not message.get("scheduled")
                       and (not message.get("expires_at_ms") or message["expires_at_ms"] > now_ms)
                       and message.get("message_id") not in hidden), {})
        return PersonalChannelDescriptor(
            conversation_id=channel.conversation_id,
            title=channel.title,
            username=channel.channel_username,
            subscriber_count=len(channel.participant_user_ids),
            latest_message_id=latest.get("message_id", ""),
            latest_message_text=latest.get("text", ""),
            latest_message_at_ms=latest.get("created_at_ms", 0),
            avatar_attachment_id=channel.avatar_attachment_id,
        )

    def _personal_channel_snapshot(self, actor: str) -> PersonalChannelResponsePayload:
        user = self._state.users[actor]
        choices = [self._personal_channel_descriptor(channel, actor)
                   for channel in self._personal_channel_choices(actor)]
        selected = next((channel for channel in choices
                         if channel.conversation_id == user.personal_channel_id), None)
        return PersonalChannelResponsePayload(actor, user.personal_channel_revision, selected, choices)

    def personal_channel(self, actor: str) -> PersonalChannelResponsePayload:
        with self._membership_lock:
            return self._personal_channel_snapshot(actor)

    def personal_channel_for(self, owner: str, viewer: str) -> PersonalChannelDescriptor | None:
        with self._membership_lock:
            user = self._state.users.get(owner)
            channel = self._state.conversations.get(user.personal_channel_id) if user else None
            if not self._can_use_personal_channel(channel, owner):
                return None
            return self._personal_channel_descriptor(channel, viewer)

    def update_personal_channel(self, actor: str, conversation_id: str, revision: int) -> PersonalChannelResponsePayload:
        with self._membership_lock, self._state.persistence_guard():
            user = self._state.users[actor]
            if not isinstance(conversation_id, str) or type(revision) is not int or revision < 0:
                raise ServiceError(ErrorCode.INVALID_PERSONAL_CHANNEL)
            if revision != user.personal_channel_revision:
                raise ServiceError(ErrorCode.PERSONAL_CHANNEL_CONFLICT)
            if conversation_id and not any(channel.conversation_id == conversation_id
                                           for channel in self._personal_channel_choices(actor)):
                raise ServiceError(ErrorCode.INVALID_PERSONAL_CHANNEL)
            previous = user.personal_channel_id
            if previous == conversation_id:
                return self._personal_channel_snapshot(actor)
            user.personal_channel_id = conversation_id
            user.personal_channel_revision += 1
            try:
                self._state.save_runtime_state()
            except Exception:
                user.personal_channel_id = previous
                user.personal_channel_revision = revision
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your personal channel. Try again.") from None
            return self._personal_channel_snapshot(actor)

    def profile_photos(self, actor: str) -> dict:
        with self._membership_lock:
            return self._profile_photos_snapshot(actor)

    def _profile_photos_snapshot(self, actor: str) -> dict:
        user = self._state.users[actor]
        photos = list(dict.fromkeys(
            ([user.avatar_attachment_id] if user.avatar_attachment_id else []) + user.profile_photos
        ))
        return {
            "user_id": actor,
            "revision": user.profile_photo_revision,
            "current_photo_id": user.avatar_attachment_id,
            "photo_ids": photos,
        }

    def _save_profile_photo_choice(self, actor: str, attachment_id: str) -> str:
        user = self._state.users[actor]
        previous = user.avatar_attachment_id
        if previous == attachment_id:
            return previous
        previous_history = user.profile_photos
        previous_revision = user.profile_photo_revision
        history = list(dict.fromkeys(([previous] if previous else []) + previous_history))
        removed = {}
        if attachment_id:
            user.profile_photos = [attachment_id] + [photo for photo in history if photo != attachment_id]
        else:
            user.profile_photos = []
            for photo_id in history:
                photo = self._remove_bound_avatar(photo_id, actor, None)
                if photo is not None:
                    removed[photo_id] = photo
        user.avatar_attachment_id = attachment_id
        user.profile_photo_revision += 1
        try:
            self._state.save_runtime_state()
        except Exception:
            user.avatar_attachment_id = previous
            user.profile_photos = previous_history
            user.profile_photo_revision = previous_revision
            self._state.avatar_blobs.update(removed)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not save the profile photo. Try again.") from None
        return attachment_id

    def update_profile_avatar(self, actor: str, attachment_id: str) -> str:
        with self._membership_lock, self._state.persistence_guard():
            photo = self._state.avatar_blobs.get(attachment_id) if isinstance(attachment_id, str) else None
            if photo is not None:
                if photo.user_id != actor or photo.conversation_id is not None:
                    raise ServiceError(ErrorCode.ATTACHMENT_ACCESS_DENIED)
            else:
                self._require_avatar_attachment(attachment_id, actor)
            return self._save_profile_photo_choice(actor, attachment_id)

    def delete_profile_photo(self, actor: str, photo_id: str, revision: int) -> dict:
        with self._membership_lock, self._state.persistence_guard():
            user = self._state.users[actor]
            if type(revision) is not int or not isinstance(photo_id, str) or not photo_id:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            if revision != user.profile_photo_revision:
                raise ServiceError(ErrorCode.PROFILE_PHOTOS_CONFLICT)
            photos = self._profile_photos_snapshot(actor)["photo_ids"]
            if photo_id not in photos:
                raise ServiceError(ErrorCode.ATTACHMENT_ACCESS_DENIED)
            previous = user.avatar_attachment_id
            previous_history = user.profile_photos
            previous_revision = user.profile_photo_revision
            user.profile_photos = [photo for photo in photos if photo != photo_id]
            if previous == photo_id:
                user.avatar_attachment_id = next(iter(user.profile_photos), "")
            removed = self._remove_bound_avatar(photo_id, actor, None)
            user.profile_photo_revision += 1
            try:
                self._state.save_runtime_state()
            except Exception:
                user.avatar_attachment_id = previous
                user.profile_photos = previous_history
                user.profile_photo_revision = previous_revision
                if removed is not None:
                    self._state.avatar_blobs[photo_id] = removed
                raise ServiceError(ErrorCode.UNKNOWN, "Could not delete the profile photo. Try again.") from None
            return self._profile_photos_snapshot(actor)

    def update_conversation_avatar(self, conversation_id: str, actor: str,
                                   attachment_id: str) -> tuple[ConversationDescriptor, bool]:
        with self._membership_lock, self._state.persistence_guard():
            conversation = self._require_participant(conversation_id, actor)
            kind = conversation.effective_peer_kind
            if kind in ("channel", "group"):
                if not self._may_edit_conversation_info(conversation, actor):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            elif attachment_id != "":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            self._require_avatar_attachment(attachment_id, actor, conversation_id)
            previous = conversation.avatar_attachment_id
            if previous == attachment_id:
                return self._descriptor(conversation), False
            old_blob = self._remove_bound_avatar(previous, None, conversation_id)
            conversation.avatar_attachment_id = attachment_id
            try:
                self._save_conversation_change(conversation)
            except ServiceError:
                conversation.avatar_attachment_id = previous
                if old_blob is not None:
                    self._state.avatar_blobs[previous] = old_blob
                raise
            return self._descriptor(conversation), True

    @staticmethod
    def _validate_avatar_image(content_b64: str) -> None:
        if not isinstance(content_b64, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if len(content_b64) > ((MAX_AVATAR_SIZE_BYTES + 2) // 3) * 4:
            raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
        if content_b64:
            try:
                image = base64.b64decode(content_b64, validate=True)
            except (binascii.Error, ValueError) as exc:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from exc
            if len(image) > MAX_AVATAR_SIZE_BYTES:
                raise ServiceError(ErrorCode.ATTACHMENT_TOO_LARGE)
            if len(image) < 45 or not image.startswith(b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR"):
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            width = int.from_bytes(image[16:20], "big")
            height = int.from_bytes(image[20:24], "big")
            if not (0 < width <= 1024 and width == height and image.endswith(b"\x00\x00\x00\x00IEND\xaeB`\x82")):
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)

    def upload_avatar(self, actor: str, conversation_id: str, content_b64: str) -> tuple[str, ConversationDescriptor | None]:
        if not isinstance(conversation_id, str):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        self._validate_avatar_image(content_b64)
        with self._membership_lock, self._state.persistence_guard():
            conversation = self._require_participant(conversation_id, actor) if conversation_id else None
            if conversation is not None:
                if conversation.effective_peer_kind not in ("channel", "group"):
                    raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
                if not self._may_edit_conversation_info(conversation, actor):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            target = conversation if conversation is not None else self._state.users[actor]
            previous = target.avatar_attachment_id
            if not conversation_id:
                replacement = "photo_" + secrets.token_hex(16) if content_b64 else ""
                if replacement:
                    self._state.avatar_blobs[replacement] = AvatarBlobRecord(replacement, actor, None, content_b64)
                try:
                    return self._save_profile_photo_choice(actor, replacement), None
                except Exception:
                    self._state.avatar_blobs.pop(replacement, None)
                    raise
            replacement = "photo_" + secrets.token_hex(16) if content_b64 else ""
            if replacement == previous:
                return previous, None
            previous_blob = self._remove_bound_avatar(previous, None if conversation_id else actor, conversation_id or None)
            if replacement:
                self._state.avatar_blobs[replacement] = AvatarBlobRecord(
                    replacement, None if conversation_id else actor, conversation_id or None, content_b64,
                )
            target.avatar_attachment_id = replacement
            try:
                if conversation is None:
                    self._state.save_runtime_state()
                else:
                    self._save_conversation_change(conversation)
            except Exception:
                target.avatar_attachment_id = previous
                self._state.avatar_blobs.pop(replacement, None)
                if previous_blob is not None:
                    self._state.avatar_blobs[previous] = previous_blob
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the photo. Try again.") from None
            return replacement, self._descriptor(conversation) if conversation is not None else None

    def create_conversation(
        self,
        *,
        creator_user_id: str,
        other_user_ids: list[str],
        title: str = "",
        peer_kind: str = "group",
        channel_username: str = "",
        channel_description: str = "",
        auto_delete_seconds: int | None = None,
        avatar_content_b64: str = "",
    ) -> ConversationDescriptor:
        self._validate_avatar_image(avatar_content_b64)
        with self.message_mutation():
            if peer_kind not in ("group", "channel"):
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            if not isinstance(title, str) or not isinstance(other_user_ids, list):
                raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
            if auto_delete_seconds is not None:
                if peer_kind != "group":
                    raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
                self._validate_auto_delete_seconds(auto_delete_seconds)
            if peer_kind == "channel":
                title, channel_description = self._validate_channel_profile(title, channel_description)
                if channel_username != "":
                    channel_username = self._normalize_channel_username(channel_username)
                    self._require_available_channel_username(channel_username)
            elif channel_username != "" or channel_description != "":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            participants: list[str] = [creator_user_id]
            for uid in other_user_ids:
                if not isinstance(uid, str):
                    raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
                if uid == creator_user_id:
                    continue
                if uid in participants:
                    continue
                if uid not in self._state.users:
                    raise ServiceError(ErrorCode.UNKNOWN_USER)
                self._require_group_invite_allowed(creator_user_id, uid)
                participants.append(uid)
            if peer_kind == "group" and len(participants) < 2:
                raise ServiceError(ErrorCode.CONVERSATION_TOO_FEW_PARTICIPANTS)

            period = auto_delete_seconds
            if period is None:
                period = self._default_auto_delete(creator_user_id) if peer_kind == "group" else 0
            conversation_id = "conv_chat_" + secrets.token_hex(16)
            photo_id = "photo_" + secrets.token_hex(16) if avatar_content_b64 else ""
            record = ConversationRecord(
                conversation_id=conversation_id,
                participant_user_ids=participants,
                messages=[],
                title=title,
                peer_kind=peer_kind,
                channel_username=channel_username,
                channel_description=channel_description,
                auto_delete_seconds=period,
                avatar_attachment_id=photo_id,
            )
            # M103: creator becomes the owner. Other participants are
            # implicit members (no entry until promoted).
            record.roles[creator_user_id] = "owner"
            self._state.conversations[conversation_id] = record
            if photo_id:
                self._state.avatar_blobs[photo_id] = AvatarBlobRecord(
                    photo_id, None, conversation_id, avatar_content_b64,
                )
            try:
                with self._apply_invitation_archive(record, creator_user_id, participants[1:]):
                    self._state.save_runtime_state()
            except Exception:
                self._state.conversations.pop(conversation_id, None)
                if photo_id:
                    self._state.avatar_blobs.pop(photo_id, None)
                raise ServiceError(ErrorCode.UNKNOWN, "Could not create the conversation. Try again.") from None
            return self._descriptor(record)

    def _direct_conversation(self, actor: str, target: str) -> ConversationRecord | None:
        # Caller holds the membership guard; share checks never reopen a hidden chat.
        peers = {actor, target}
        return min((conversation for conversation in self._state.conversations.values()
                    if conversation.effective_peer_kind == "user"
                    and set(conversation.participant_user_ids) == peers),
                   key=lambda conversation: conversation.conversation_id, default=None)

    def open_direct(self, actor: str, target: str) -> tuple[ConversationDescriptor, list[tuple[str, ConversationDescriptor]]]:
        if not isinstance(target, str) or target not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        participants = [actor] if actor == target else [actor, target]
        with self.message_mutation():
            existing = self._direct_conversation(actor, target)
            if existing is not None:
                key = (actor, existing.conversation_id)
                view = self._state.history_views.get(key)
                reopened = view is not None and view.hidden_from_list
                if reopened:
                    self._state.history_views[key] = replace(view, hidden_from_list=False)
                    try:
                        self._state.save_runtime_state()
                    except Exception:
                        self._state.history_views[key] = view
                        raise ServiceError(ErrorCode.UNKNOWN, "Could not reopen the conversation. Try again.") from None
                descriptor = self._descriptor(existing, viewer_user_id=actor)
                return descriptor, [(actor, descriptor)] if reopened else []
            if actor == target:
                conversation_id = "conv_saved_" + secrets.token_hex(16)
            else:
                conversation_id = "conv_chat_" + secrets.token_hex(16)
            conversation = ConversationRecord(conversation_id=conversation_id, participant_user_ids=participants,
                                              messages=[], peer_kind="user",
                                              auto_delete_seconds=self._default_auto_delete(actor) if actor != target else 0)
            self._state.conversations[conversation_id] = conversation
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.conversations.pop(conversation_id, None)
                raise ServiceError(ErrorCode.UNKNOWN, "Could not open the chat. Try again.") from None
            updates = [(user, self._descriptor(conversation, viewer_user_id=user)) for user in participants]
            return updates[0][1], updates

    def _saved_messages_owner(self, actor: str) -> ConversationRecord | None:
        return min((conversation for conversation in self._state.conversations.values()
                    if conversation.effective_peer_kind == "user"
                    and conversation.participant_user_ids == [actor]),
                   key=lambda conversation: conversation.conversation_id, default=None)

    def _saved_group_descriptor(self, actor: str, conversation: ConversationRecord,
                                group: SavedMessageGroupRecords) -> SavedMessageGroupDescriptor:
        source_id = ""
        peer_id = ""
        can_open = False
        if group.kind == "notes":
            title = "My Notes"
            peer_id = actor
        elif group.kind == "hidden_author":
            title = "Hidden Author"
        elif group.kind == "author":
            user = self._state.users.get(group.source)
            title = user.public_display_name if user is not None else "Deleted Account"
            peer_id = group.source
        else:
            source = self._state.conversations.get(group.source)
            if source is not None and actor in source.participant_user_ids and self.conversation_visible(actor, group.source):
                title = self._viewer_title(source, actor)
                source_id = source.conversation_id
                can_open = True
                if source.effective_peer_kind == "user":
                    peer_id = next((user for user in source.participant_user_ids if user != actor), actor)
            else:
                title = "Unavailable chat"
        last = self._descriptor(conversation, viewer_user_id=actor, messages=[group.messages[-1]]).messages[0]
        return SavedMessageGroupDescriptor(
            group_id=group.group_id, kind=group.kind, title=title, message_count=len(group.messages),
            last_message=last, source_conversation_id=source_id, peer_user_id=peer_id,
            can_open_source=can_open,
        )

    def list_saved_message_groups(self, actor: str, before: str = "",
                                  limit: int = 50) -> SavedMessageGroupsResponsePayload:
        with self._membership_lock, self._delivery_lock, self._state.persistence_guard():
            saved_page_limit(limit)
            conversation = self._saved_messages_owner(actor)
            if conversation is None:
                if before:
                    raise invalid_saved_page()
                if not isinstance(before, str):
                    raise invalid_saved_page()
                return SavedMessageGroupsResponsePayload("", [], "")
            records = saved_message_groups(conversation, actor, self._visible_history(conversation, actor))
            page, next_before = saved_group_page(records, actor, conversation.conversation_id, before, limit)
            return SavedMessageGroupsResponsePayload(
                conversation.conversation_id,
                [self._saved_group_descriptor(actor, conversation, group) for group in page], next_before,
                version=conversation.change_seq,
            )

    def saved_message_group_history(self, actor: str, group_id: str, before_message_id: str = "",
                                     limit: int = 50) -> SavedMessageGroupHistoryResponsePayload:
        with self._membership_lock, self._delivery_lock, self._state.persistence_guard():
            saved_page_limit(limit)
            if not isinstance(group_id, str) or not group_id or len(group_id) > 128:
                raise invalid_saved_page()
            conversation = self._saved_messages_owner(actor)
            groups = (saved_message_groups(conversation, actor, self._visible_history(conversation, actor))
                      if conversation is not None else [])
            group = next((candidate for candidate in groups if candidate.group_id == group_id), None)
            if group is None:
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE, "These saved messages are no longer available.")
            page, before, more = saved_group_history_page(group, before_message_id, limit)
            descriptor = self._descriptor(conversation, viewer_user_id=actor, messages=page,
                                          next_before_message_id=before, has_more=more)
            return SavedMessageGroupHistoryResponsePayload(
                group_id, self._saved_group_descriptor(actor, conversation, group), descriptor,
            )

    def clear_saved_messages(self, conversation_id: str, actor: str, remove: bool) -> SavedMessagesHistoryUpdatedPayload:
        if type(remove) is not bool:
            raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
        # Other whole-state saves must wait until removal commits or rolls back.
        with (self._membership_lock, self._delivery_lock, self._state.conversation_preferences_lock,
              self._state.persistence_guard()):
            conversation = self._require_participant(conversation_id, actor)
            if conversation.effective_peer_kind != "user" or conversation.participant_user_ids != [actor]:
                raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
            pending = [message for message in conversation.messages
                       if not remove and message.get("scheduled") and not message.get("deleted")]
            removed_ids = {key for message in conversation.messages for key in message_attachment_ids(message)}
            if remove:
                removed_ids.update(key for key, attachment in self._state.attachments.copy().items()
                                   if attachment.conversation_id == conversation_id)
            old_history = conversation.messages, conversation.read_markers, conversation.changes, conversation.change_seq
            queue_key = (actor, conversation_id)
            records = (self._state.drafts, self._state.conversation_mutes,
                       self._state.conversation_preference_versions)
            previous = [mapping.get(queue_key) for mapping in records]
            flags = (self._state.pinned_conversations, self._state.archived_conversations,
                     self._state.conversation_unread_marks)
            previous_flags = [set(mapping[actor]) if actor in mapping else None for mapping in flags]
            if remove:
                self._state.conversations.pop(conversation_id)
                for mapping in records:
                    mapping.pop(queue_key, None)
                for mapping in flags:
                    if actor in mapping:
                        mapping[actor].discard(conversation_id)
                        if not mapping[actor]:
                            mapping.pop(actor)
            else:
                conversation.messages = pending
                conversation.read_markers = {}
                conversation.changes = []
                conversation.change_seq += 1
            referenced = self._retained_attachment_locations(removed_ids)
            orphaned = {key: self._state.attachments[key] for key in removed_ids - referenced.keys() if key in self._state.attachments}
            moved = {}
            for key in orphaned:
                self._state.attachments.pop(key)
            if remove:
                for key, locations in referenced.items():
                    attachment = self._state.attachments.get(key)
                    if attachment is not None and attachment.conversation_id == conversation_id:
                        moved[key] = attachment
                        self._state.attachments[key] = replace(attachment, conversation_id=min(locations))
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.attachments.update(orphaned)
                self._state.attachments.update(moved)
                if remove:
                    self._state.conversations[conversation_id] = conversation
                    for mapping, value in zip(records, previous):
                        if value is not None:
                            mapping[queue_key] = value
                    for mapping, value in zip(flags, previous_flags):
                        if value is not None:
                            mapping[actor] = value
                else:
                    conversation.messages, conversation.read_markers, conversation.changes, conversation.change_seq = old_history
                raise ServiceError(ErrorCode.UNKNOWN, "Could not clear Saved Messages. Try again.") from None
        for record in orphaned.values():
            try:
                self._attachment_store.discard(record.storage_key)
            except OSError:
                pass  # Bytes are no longer addressable from the durable attachment index.
        return SavedMessagesHistoryUpdatedPayload(
            conversation_id, remove, None if remove else self._descriptor(conversation, viewer_user_id=actor),
        )

    def update_conversation_history(self, conversation_id: str, actor: str, remove: bool,
                                    for_everyone: bool) -> list[tuple[str, SavedMessagesHistoryUpdatedPayload]]:
        if not isinstance(conversation_id, str) or type(remove) is not bool or type(for_everyone) is not bool:
            raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
        with (self._membership_lock, self._delivery_lock,
              self._state.account_settings_lock, self._state.persistence_guard()):
            conversation = self._require_participant(conversation_id, actor)
            direct = conversation.effective_peer_kind == "user" and len(conversation.participant_user_ids) == 2
            if not direct and (conversation.effective_peer_kind != "group" or for_everyone or remove):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            recipients = conversation.participant_user_ids if for_everyone else [actor]
            cleared = [message for message in conversation.messages if not message.get("scheduled")]
            ids = {message["message_id"] for message in cleared}
            before = conversation.messages, conversation.read_markers, conversation.change_seq, list(conversation.changes)
            previous = {uid: self._state.history_views.get((uid, conversation_id)) for uid in recipients}
            draft_key = (actor, conversation_id)
            old_draft = self._state.drafts.pop(draft_key, None) if remove else None
            version = conversation.change_seq + 1
            for uid in recipients:
                view = previous[uid]
                own = uid == actor
                hidden = remove if own else bool(view and view.hidden_from_list)
                old_ids = view.hidden_message_ids if view else set()
                self._state.history_views[(uid, conversation_id)] = ConversationHistoryView(
                    uid, conversation_id, version, hidden, old_ids | ids,
                )
            orphaned = {}
            if for_everyone:
                conversation.messages = [message for message in conversation.messages if message.get("scheduled")]
                conversation.read_markers = {}
                conversation.changes = []
                removed_ids = {key for message in cleared for key in message_attachment_ids(message)}
                referenced = self._retained_attachment_locations(removed_ids)
                for key in removed_ids - referenced.keys():
                    if key in self._state.attachments:
                        orphaned[key] = self._state.attachments.pop(key)
            try:
                self._save_conversation_change(conversation)
            except ServiceError:
                conversation.messages, conversation.read_markers, conversation.change_seq, conversation.changes = before
                self._state.attachments.update(orphaned)
                if old_draft is not None:
                    self._state.drafts[draft_key] = old_draft
                for uid, view in previous.items():
                    if view is None:
                        self._state.history_views.pop((uid, conversation_id), None)
                    else:
                        self._state.history_views[(uid, conversation_id)] = view
                raise
            result = []
            for uid in recipients:
                hidden = not self.conversation_visible(uid, conversation_id)
                descriptor = None if hidden else self._descriptor(conversation, viewer_user_id=uid)
                result.append((uid, SavedMessagesHistoryUpdatedPayload(conversation_id, hidden, descriptor)))
        for record in orphaned.values():
            try:
                self._attachment_store.discard(record.storage_key)
            except OSError:
                pass  # Durable attachment access is already removed.
        return result

    def delete_channel(self, conversation_id: str, actor: str, confirmed: bool
                       ) -> tuple[list[str], SavedMessagesHistoryUpdatedPayload]:
        if confirmed is not True:
            raise ServiceError(ErrorCode.CHANNEL_DELETE_CONFIRMATION_REQUIRED)
        # Other whole-state saves must wait until removal commits or rolls back.
        with (self._state.calls_lock, self._membership_lock, self._delivery_lock, self._state.conversation_preferences_lock,
              self._state.persistence_guard()):
            channel = self._require_participant(conversation_id, actor)
            if channel.effective_peer_kind != "channel" or self._role_of(channel, actor) != "owner":
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            self._state.conversations.pop(conversation_id)
            ended_calls = stage_conversation_calls_end(self._state.conferences, conversation_id)
            keyed_records = (
                (self._state.drafts, lambda key, _: key[1] == conversation_id),
                (self._state.conversation_mutes, lambda key, _: key[1] == conversation_id),
                (self._state.conversation_preference_versions, lambda key, _: key[1] == conversation_id),
                (self._state.history_views, lambda key, _: key[1] == conversation_id),
                (self._state.avatar_blobs, lambda _, photo: photo.conversation_id == conversation_id),
            )
            removed_records = []
            for records, belongs in keyed_records:
                removed = {key: value for key, value in records.copy().items() if belongs(key, value)}
                for key in removed:
                    records.pop(key)
                removed_records.append((records, removed))
            flag_owners = []
            for flags in (self._state.pinned_conversations, self._state.archived_conversations,
                          self._state.conversation_unread_marks):
                for user_id, peers in flags.items():
                    if conversation_id in peers:
                        peers.remove(conversation_id)
                        flag_owners.append((flags, user_id))
            original_attachments = {key: attachment for key, attachment in self._state.attachments.items()
                                    if attachment.conversation_id == conversation_id}
            retained = self._retained_attachment_locations(set(original_attachments))
            for key, attachment in original_attachments.items():
                if key in retained:
                    self._state.attachments[key] = replace(attachment, conversation_id=min(retained[key]))
                else:
                    self._state.attachments.pop(key)
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.conversations[conversation_id] = channel
                self._state.conferences.update(ended_calls)
                for records, removed in removed_records:
                    records.update(removed)
                for flags, user_id in flag_owners:
                    flags[user_id].add(conversation_id)
                self._state.attachments.update(original_attachments)
                raise ServiceError(ErrorCode.UNKNOWN, "Could not delete the channel. Try again.") from None
            discard_conference_rooms(
                self._state.conference_rooms, self._state.conference_media_routes, set(ended_calls),
            )
            for upload in self._uploads.copy().values():
                if isinstance(upload, _UploadSession) and upload.conversation_id == conversation_id:
                    self.uploads.discard(upload)
        for key in original_attachments.keys() - retained.keys():
            try:
                self._attachment_store.discard(original_attachments[key].storage_key)
            except OSError:
                pass  # Durable attachment access is already removed.
        return list(channel.participant_user_ids), SavedMessagesHistoryUpdatedPayload(conversation_id, True, None)

    def add_participant(
        self, *, conversation_id: str, actor_user_id: str, new_user_id: str
    ) -> ConversationDescriptor:
        with self._membership_lock:
            conversation = self._require_participant(conversation_id, actor_user_id)
            if conversation.peer_kind == "user":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            # M103: only admins/owner may add members. Legacy/seeded
            # conversations with an empty roles map are exempt — gating
            # only applies once a conversation has been explicitly stamped
            # with roles via create_conversation, including two-person groups.
            requires_manager = (conversation.effective_peer_kind == "channel"
                                or not self._group_policy(conversation).allowed & GroupPermission.ADD_MEMBERS)
            if requires_manager and self._role_of(conversation, actor_user_id) not in ("owner", "admin"):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if new_user_id not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            if new_user_id in conversation.participant_user_ids:
                raise ServiceError(ErrorCode.CONVERSATION_PARTICIPANT_ALREADY_PRESENT)
            self._require_group_invite_allowed(actor_user_id, new_user_id)
            with self._apply_invitation_archive(conversation, actor_user_id, [new_user_id]):
                with self._save_invite_changes(conversation, membership_changed=True):
                    conversation.participant_user_ids.append(new_user_id)
                    conversation.join_requests.pop(new_user_id, None)
            return self._descriptor(conversation)

    def _apply_invitation_archive(self, conversation: ConversationRecord, inviter: str, invited: list[str]):
        if self._archive_service is None or conversation.effective_peer_kind not in ("group", "channel"):
            return nullcontext()
        return self._archive_service.incoming_message(
            conversation, inviter, first=False, now_ms=self._now_ms(), invited_user_ids=invited,
        )

    @staticmethod
    def _validate_channel_profile(title: str, description: str) -> tuple[str, str]:
        if not isinstance(title, str) or not 1 <= len(title.strip()) <= 128:
            raise ServiceError(ErrorCode.CHANNEL_TITLE_REQUIRED)
        if not isinstance(description, str) or len(description.strip()) > 255:
            raise ServiceError(ErrorCode.INVALID_CHANNEL_DESCRIPTION)
        return title.strip(), description.strip()

    @staticmethod
    def _normalize_channel_username(username: str) -> str:
        if not isinstance(username, str) or not username.isascii():
            raise ServiceError(ErrorCode.INVALID_CHANNEL_USERNAME)
        normalized = username.strip().removeprefix("@").lower()
        if not CHANNEL_USERNAME_PATTERN.fullmatch(normalized):
            raise ServiceError(ErrorCode.INVALID_CHANNEL_USERNAME)
        return normalized

    def _public_channel(self, username: str) -> ConversationRecord:
        username = self._normalize_channel_username(username)
        channel = next((candidate for candidate in self._state.conversations.values()
                        if candidate.channel_username == username and candidate.effective_peer_kind == "channel"), None)
        if channel is None:
            raise ServiceError(ErrorCode.CHANNEL_NOT_FOUND)
        return channel

    def lookup_public_channel(self, username: str, user_id: str) -> ChannelLookupResponsePayload:
        with self._membership_lock:
            channel = self._public_channel(username)
            return ChannelLookupResponsePayload(
                conversation_id=channel.conversation_id,
                title=channel.title,
                username=channel.channel_username,
                joined=user_id in channel.participant_user_ids,
                description=channel.channel_description,
            )

    def join_public_channel(self, username: str, user_id: str) -> tuple[ConversationDescriptor, bool]:
        with self._membership_lock:
            channel = self._public_channel(username)
            if user_id in channel.participant_user_ids:
                return self._descriptor(channel), False
            with self._save_invite_changes(channel, membership_changed=True):
                channel.participant_user_ids.append(user_id)
                channel.join_requests.pop(user_id, None)
            return self._descriptor(channel), True

    def set_public_channel_username(self, conversation_id: str, user_id: str, username: str) -> ConversationDescriptor:
        with self._membership_lock, self._state.persistence_guard():
            channel = self._require_participant(conversation_id, user_id)
            if channel.effective_peer_kind != "channel":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            if self._role_of(channel, user_id) != "owner":
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            normalized = "" if isinstance(username, str) and not username.strip() else self._normalize_channel_username(username)
            if normalized == channel.channel_username:
                return self._descriptor(channel)
            if normalized:
                self._require_available_channel_username(normalized)
            previous = channel.channel_username
            channel.channel_username = normalized
            try:
                self._save_conversation_change(channel)
            except ServiceError:
                channel.channel_username = previous
                raise
            return self._descriptor(channel)

    def update_channel_profile(self, conversation_id: str, user_id: str, title: str, description: str,
                               username: str) -> tuple[ConversationDescriptor, bool]:
        with self._membership_lock, self._state.persistence_guard():
            channel = self._require_participant(conversation_id, user_id)
            if channel.effective_peer_kind != "channel":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            if self._role_of(channel, user_id) != "owner":
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            title, description = self._validate_channel_profile(title, description)
            normalized = "" if isinstance(username, str) and not username.strip() else self._normalize_channel_username(username)
            previous = channel.title, channel.channel_description, channel.channel_username
            updated = title, description, normalized
            if previous == updated:
                return self._descriptor(channel), False
            if normalized and normalized != channel.channel_username:
                self._require_available_channel_username(normalized)
            channel.title, channel.channel_description, channel.channel_username = updated
            try:
                self._save_conversation_change(channel)
            except ServiceError:
                channel.title, channel.channel_description, channel.channel_username = previous
                raise
            return self._descriptor(channel), True

    def _may_edit_conversation_info(self, conversation: ConversationRecord, actor: str) -> bool:
        return self._role_of(conversation, actor) in ("owner", "admin") or (
            conversation.effective_peer_kind == "group"
            and bool(self._group_policy(conversation).allowed & GroupPermission.CHANGE_INFO)
        )

    def update_group_profile(self, conversation_id: str, actor: str, title: str, description: str,
                             version: int) -> tuple[ConversationDescriptor, bool]:
        if (not isinstance(conversation_id, str) or not isinstance(title, str) or not isinstance(description, str)
                or type(version) is not int
                or any(ord(char) == 0 or 0xD800 <= ord(char) <= 0xDFFF for char in title + description)):
            raise ServiceError(ErrorCode.INVALID_GROUP_PROFILE)
        title, description = title.strip(), description.strip()
        if not 1 <= len(title) <= 128 or len(description) > 255:
            raise ServiceError(ErrorCode.INVALID_GROUP_PROFILE, "Enter a group name and a description of up to 255 characters.")
        with self._membership_lock, self._state.persistence_guard():
            group = self._require_participant(conversation_id, actor)
            if group.effective_peer_kind != "group":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            if not self._may_edit_conversation_info(group, actor):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            previous = group.title, group.channel_description
            if version != group.change_seq:
                raise ServiceError(ErrorCode.GROUP_PROFILE_CONFLICT, "The group was changed. Reopen its details and try again.")
            if previous == (title, description):
                return self._descriptor(group), False
            group.title, group.channel_description = title, description
            try:
                self._save_conversation_change(group)
            except ServiceError:
                group.title, group.channel_description = previous
                raise
            return self._descriptor(group), True

    def _require_available_channel_username(self, username: str) -> None:
        if any(candidate.channel_username == username for candidate in self._state.conversations.values()):
            raise ServiceError(ErrorCode.CHANNEL_USERNAME_TAKEN)

    def transfer_channel_owner(self, conversation_id: str, actor: str, target_user_id: str) -> ConversationDescriptor:
        with self._membership_lock, self._state.persistence_guard():
            channel = self._require_participant(conversation_id, actor)
            if channel.effective_peer_kind != "channel":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            if self._role_of(channel, actor) != "owner":
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if target_user_id not in channel.participant_user_ids or target_user_id not in self._state.users:
                raise ServiceError(ErrorCode.CONVERSATION_PARTICIPANT_NOT_PRESENT)
            if target_user_id == actor:
                return self._descriptor(channel)
            previous = dict(channel.roles)
            channel.roles[actor] = "admin"
            channel.roles[target_user_id] = "owner"
            try:
                self._save_conversation_change(channel)
            except ServiceError:
                channel.roles = previous
                raise
            return self._descriptor(channel)

    def _save_conversation_change(self, conversation: ConversationRecord) -> None:
        sequence, changes = conversation.change_seq, list(conversation.changes)
        self._record_change(conversation, kind="conversation_updated")
        try:
            self._state.save_runtime_state()
        except Exception:
            conversation.change_seq = sequence
            conversation.changes = changes
            raise ServiceError(ErrorCode.UNKNOWN, "Could not save the conversation change. Try again.") from None

    def _require_invite_manager(self, conversation_id: str, user_id: str) -> ConversationRecord:
        conversation = self._require_participant(conversation_id, user_id)
        if conversation.effective_peer_kind not in ("group", "channel"):
            raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
        if self._role_of(conversation, user_id) not in ("owner", "admin"):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
        return conversation

    @contextmanager
    def _save_invite_changes(self, conversation: ConversationRecord, *, membership_changed: bool = False):
        with self._state.persistence_guard():
            members = list(conversation.participant_user_ids)
            links = dict(conversation.invite_links)
            pending = dict(conversation.join_requests)
            try:
                yield
                if membership_changed:
                    self._save_conversation_change(conversation)
                else:
                    self._state.save_runtime_state()
            except Exception as exc:
                conversation.participant_user_ids = members
                conversation.invite_links = links
                conversation.join_requests = pending
                if isinstance(exc, ServiceError):
                    raise
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the invitation change. Try again.") from None

    def _new_invite_link(self) -> tuple[str, str]:
        for _ in range(8):
            try:
                token = "iv1_" + secrets.token_urlsafe(24)
            except Exception:
                raise ServiceError(ErrorCode.UNKNOWN, "Could not generate an invitation. Try again.") from None
            invite_id = hashlib.sha256(token.encode("ascii")).hexdigest()
            if not any(invite_id in record.invite_links for record in self._state.conversations.values()):
                break
        else:
            raise ServiceError(ErrorCode.UNKNOWN, "Could not generate an invitation. Try again.")
        return invite_id, token

    def invite_link_source(
        self, conversation_id: str, actor: str, invite_id: str, token: str,
    ) -> InviteLinkSourceResponsePayload:
        if (not isinstance(conversation_id, str) or not 0 < len(conversation_id) <= 1024
                or "\0" in conversation_id):
            raise ServiceError(ErrorCode.INVALID_INVITE_POLICY)
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            if (not isinstance(token, str) or not INVITE_TOKEN_PATTERN.fullmatch(token)
                    or not isinstance(invite_id, str)
                    or hashlib.sha256(token.encode("ascii")).hexdigest() != invite_id):
                raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
            link = conversation.invite_links.get(invite_id)
            if (link is None or type(link.approval_required) is not bool
                    or type(link.expires_at_ms) is not int or not 0 <= link.expires_at_ms <= 2**63 - 1
                    or not isinstance(link.permanent_token, str)):
                raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
            link = self._require_active_invite(conversation, invite_id)
            permanent = bool(link.permanent_token)
            if permanent and (link.permanent_token != token or link.approval_required
                              or link.expires_at_ms != 0):
                raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
            # The caller supplies the issued code. This read never issues or redeems one.
            return InviteLinkSourceResponsePayload(
                conversation_id, invite_id, token, "telegram-like://join/" + token,
                link.approval_required, link.expires_at_ms, permanent,
            )

    def ensure_primary_invite_link(
        self, conversation_id: str, actor: str,
    ) -> InviteLinkPrimaryResponsePayload:
        if not isinstance(conversation_id, str) or not 0 < len(conversation_id) <= 1024:
            raise ServiceError(ErrorCode.INVALID_INVITE_POLICY)
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            primary = [(identifier, link) for identifier, link in conversation.invite_links.items()
                       if link.creator_user_id == actor and link.permanent_token]
            if len(primary) > 1:
                raise ServiceError(ErrorCode.UNKNOWN, "The primary invitation is unavailable.")
            if primary:
                identifier, link = primary[0]
                token = link.permanent_token
                if (type(link.approval_required) is not bool or link.approval_required
                        or type(link.expires_at_ms) is not int or link.expires_at_ms != 0
                        or not isinstance(token, str) or not INVITE_TOKEN_PATTERN.fullmatch(token)
                        or hashlib.sha256(token.encode("ascii")).hexdigest() != identifier):
                    raise ServiceError(ErrorCode.UNKNOWN, "The primary invitation is unavailable.")
                return InviteLinkPrimaryResponsePayload(conversation_id, identifier, token, actor)
            identifier, token = self._new_invite_link()
            with self._save_invite_changes(conversation):
                conversation.invite_links[identifier] = InviteLinkRecord(False, 0, actor, token)
            return InviteLinkPrimaryResponsePayload(conversation_id, identifier, token, actor)

    def create_invite_link(
        self, conversation_id: str, actor: str, approval_required: bool, expires_at_ms: int,
    ) -> InviteLinkCreateResponsePayload:
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            if (type(approval_required) is not bool or type(expires_at_ms) is not int
                    or (expires_at_ms != 0 and not self._now_ms() < expires_at_ms <= 2**63 - 1)):
                raise ServiceError(ErrorCode.INVALID_INVITE_POLICY)
            invite_id, token = self._new_invite_link()
            with self._save_invite_changes(conversation):
                conversation.invite_links[invite_id] = InviteLinkRecord(approval_required, expires_at_ms)
            return InviteLinkCreateResponsePayload(conversation_id, invite_id, token, approval_required, expires_at_ms)

    def revoke_invite_link(self, conversation_id: str, actor: str, invite_id: str) -> None:
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            if not isinstance(invite_id, str) or invite_id not in conversation.invite_links:
                raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
            with self._save_invite_changes(conversation):
                del conversation.invite_links[invite_id]
                conversation.join_requests = {user_id: pending for user_id, pending in conversation.join_requests.items()
                                              if pending.invite_id != invite_id}

    def _require_active_invite(self, conversation: ConversationRecord, invite_id: str) -> InviteLinkRecord:
        link = conversation.invite_links.get(invite_id)
        if link is None or (link.expires_at_ms and link.expires_at_ms <= self._now_ms()):
            raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
        return link

    def list_invite_links(self, conversation_id: str, actor: str) -> InviteLinkListResponsePayload:
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            return InviteLinkListResponsePayload(conversation_id, [
                InviteLinkDescriptor(invite_id, link.approval_required, link.expires_at_ms)
                for invite_id, link in conversation.invite_links.items()
            ])

    def redeem_invite_link(self, token: str, user_id: str) -> tuple[InviteLinkRedeemResponsePayload, bool]:
        if not isinstance(token, str) or not INVITE_TOKEN_PATTERN.fullmatch(token):
            raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
        invite_id = hashlib.sha256(token.encode("ascii")).hexdigest()
        with self._membership_lock:
            conversation = next((record for record in self._state.conversations.values()
                                 if invite_id in record.invite_links), None)
            if conversation is None:
                raise ServiceError(ErrorCode.INVITE_INVALID_OR_EXPIRED)
            link = self._require_active_invite(conversation, invite_id)
            identifier = conversation.conversation_id
            if user_id in conversation.participant_user_ids:
                return InviteLinkRedeemResponsePayload(identifier, "joined", self._descriptor(conversation)), False
            if link.approval_required:
                pending = conversation.join_requests.get(user_id)
                if pending is None or pending.invite_id != invite_id:
                    with self._save_invite_changes(conversation):
                        conversation.join_requests[user_id] = JoinRequestRecord(invite_id, self._now_ms())
                return InviteLinkRedeemResponsePayload(identifier, "pending"), False
            with self._save_invite_changes(conversation, membership_changed=True):
                conversation.participant_user_ids.append(user_id)
                conversation.join_requests.pop(user_id, None)
            return InviteLinkRedeemResponsePayload(identifier, "joined", self._descriptor(conversation)), True

    def list_join_requests(self, conversation_id: str, actor: str) -> JoinRequestListResponsePayload:
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            requests = [JoinRequestDescriptor(user_id, pending.invite_id, pending.requested_at_ms, user.display_name)
                        for user_id, pending in conversation.join_requests.items()
                        if (user := self._state.users.get(user_id)) is not None]
            return JoinRequestListResponsePayload(conversation_id, sorted(requests, key=lambda request: (request.requested_at_ms, request.user_id)))

    def resolve_join_request(
        self, conversation_id: str, actor: str, user_id: str, approved: bool,
    ) -> ConversationDescriptor | None:
        if not isinstance(user_id, str) or type(approved) is not bool:
            raise ServiceError(ErrorCode.INVALID_INVITE_POLICY)
        with self._membership_lock:
            conversation = self._require_invite_manager(conversation_id, actor)
            pending = conversation.join_requests.get(user_id)
            if pending is None or user_id not in self._state.users:
                raise ServiceError(ErrorCode.JOIN_REQUEST_NOT_FOUND)
            joining = approved and user_id not in conversation.participant_user_ids
            if joining:
                self._require_active_invite(conversation, pending.invite_id)
            with self._save_invite_changes(conversation, membership_changed=joining):
                del conversation.join_requests[user_id]
                if joining:
                    conversation.participant_user_ids.append(user_id)
            return self._descriptor(conversation) if joining else None

    def _require_group_invite_allowed(self, inviter: str, invitee: str) -> None:
        settings = self._state.account_settings.get(invitee, {})
        audience = settings.get("who_can_add_to_groups", "everybody")
        with self._state.contacts_lock:
            is_contact = inviter in self._state.contacts.get(invitee, ())
        blocked = self._state.blocked_users.get(invitee, ())
        if (inviter in settings.get("group_invite_never_allow_user_ids", ())
                or any(entry.target_user_id == inviter for entry in blocked)):
            raise ServiceError(ErrorCode.GROUP_INVITE_RESTRICTED)
        if inviter in settings.get("group_invite_always_allow_user_ids", ()):
            return
        if audience == "nobody" or (audience == "contacts" and not is_contact):
            raise ServiceError(ErrorCode.GROUP_INVITE_RESTRICTED)

    def remove_participant(
        self, *, conversation_id: str, actor_user_id: str, target_user_id: str
    ) -> ConversationDescriptor:
        with self._state.calls_lock, self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor_user_id)
            if conversation.peer_kind == "user":
                raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
            if target_user_id not in conversation.participant_user_ids:
                raise ServiceError(ErrorCode.CONVERSATION_PARTICIPANT_NOT_PRESENT)
            if (conversation.effective_peer_kind == "channel" and target_user_id == actor_user_id
                    and self._role_of(conversation, target_user_id) == "owner"):
                raise ServiceError(ErrorCode.CHANNEL_OWNER_CANNOT_LEAVE)
            # Gate removal on roles for managed groups and channels. An owner
            # cannot be removed by another member via this RPC —
            # they must transfer ownership first (out of scope for M103).
            # Legacy/seeded conversations (empty roles map) skip gating.
            if (conversation.roles or conversation.effective_peer_kind == "channel") and target_user_id != actor_user_id:
                actor_role = self._role_of(conversation, actor_user_id)
                target_role = self._role_of(conversation, target_user_id)
                if actor_role not in ("owner", "admin"):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                if target_role == "owner":
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                # Admins can't kick other admins; only the owner can.
                if target_role == "admin" and actor_role != "owner":
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            with self._state.persistence_guard():
                participants, roles = list(conversation.participant_user_ids), dict(conversation.roles)
                policy = conversation.group_policy
                conversation.participant_user_ids.remove(target_user_id)
                conversation.roles.pop(target_user_id, None)
                tags = policy.get("member_tags", {})
                if target_user_id in tags:
                    conversation.group_policy = {**policy, "tag_revision": policy["tag_revision"] + 1,
                        "member_tags": {user: tag for user, tag in tags.items() if user != target_user_id}}
                ended_calls = (stage_conversation_calls_end(self._state.conferences, conversation_id)
                               if not conversation.participant_user_ids else {})
                try:
                    self._save_conversation_change(conversation)
                except ServiceError:
                    conversation.participant_user_ids = participants
                    conversation.roles = roles
                    conversation.group_policy = policy
                    self._state.conferences.update(ended_calls)
                    raise
            discard_conference_rooms(
                self._state.conference_rooms, self._state.conference_media_routes, set(ended_calls),
            )
            return self._descriptor(conversation)

    def leave_conversation(
        self, *, conversation_id: str, actor_user_id: str, confirmed: bool
    ) -> ConversationDescriptor:
        if not confirmed:
            raise ServiceError(ErrorCode.LEAVE_CONFIRMATION_REQUIRED)
        return self.remove_participant(
            conversation_id=conversation_id,
            actor_user_id=actor_user_id,
            target_user_id=actor_user_id,
        )

    def report_conversation(
        self, *, conversation_id: str, actor_user_id: str, reason: str, comment: str = "",
        message_ids: list[str] | None = None,
    ) -> None:
        if (not isinstance(conversation_id, str) or not isinstance(reason, str) or not isinstance(comment, str)
                or len(reason) > 128 or len(comment) > 4096):
            raise ServiceError(ErrorCode.INVALID_REPORT_PAYLOAD)
        normalized_reason = reason.strip()
        if not normalized_reason:
            raise ServiceError(ErrorCode.REPORT_REASON_REQUIRED)
        if message_ids is not None and (not isinstance(message_ids, list) or not 1 <= len(message_ids) <= 100
                                        or any(not isinstance(mid, str) or not mid for mid in message_ids)):
            raise ServiceError(ErrorCode.INVALID_REPORT_PAYLOAD)
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor_user_id)
            record = {
                "conversation_id": conversation_id,
                "reporter_user_id": actor_user_id,
                "reason": normalized_reason,
                "comment": comment.strip(),
            }
            if message_ids is not None:
                selected = sorted(set(message_ids))
                for mid in selected:
                    message = self._find_visible_message(conversation, mid, actor_user_id)
                    if message.get("deleted") or message["sender_user_id"] == actor_user_id:
                        raise ServiceError(ErrorCode.MESSAGE_REPORT_DENIED)
                record["message_ids"] = selected
                if any(all(existing.get(key) == value for key, value in record.items())
                       for existing in self._state.conversation_reports):
                    return
            record["created_at_ms"] = self._now_ms()
            self._state.conversation_reports.append(record)
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.conversation_reports.pop()
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the report. Try again.") from None

    # ---- M103 role management ---------------------------------------

    _VALID_ROLES = ("admin", "member")

    def set_role(
        self, *, conversation_id: str, actor_user_id: str,
        target_user_id: str, role: str,
    ) -> ConversationDescriptor:
        with self._membership_lock:
            conversation = self._require_participant(conversation_id, actor_user_id)
            if role not in self._VALID_ROLES:
                raise ServiceError(ErrorCode.CONVERSATION_INVALID_ROLE)
            if target_user_id not in conversation.participant_user_ids:
                raise ServiceError(ErrorCode.CONVERSATION_PARTICIPANT_NOT_PRESENT)
            if self._role_of(conversation, actor_user_id) != "owner":
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if self._role_of(conversation, target_user_id) == "owner":
                raise ServiceError(ErrorCode.CONVERSATION_OWNER_ROLE_IMMUTABLE)
            previous = dict(conversation.roles)
            if role == "member":
                conversation.roles.pop(target_user_id, None)
            else:
                conversation.roles[target_user_id] = role
            try:
                self._save_conversation_change(conversation)
            except ServiceError:
                conversation.roles = previous
                raise
            return self._descriptor(conversation)

    def _role_of(self, conversation: ConversationRecord, user_id: str) -> str:
        return conversation.roles.get(user_id, "member")

    def edit_message(
        self,
        *,
        conversation_id: str,
        actor_user_id: str,
        message_id: str,
        new_text: str,
        formatting: dict | None = None,
    ) -> MessageEditedPayload:
        with self._membership_lock, self._delivery_lock:
            conversation = self.require_post_management(conversation_id, actor_user_id)
            message = self._find_visible_message(conversation, message_id, actor_user_id, allow_schedule=True)
            if message["sender_user_id"] != actor_user_id and conversation.effective_peer_kind != "channel":
                raise ServiceError(ErrorCode.MESSAGE_EDIT_DENIED)
            if message.get("deleted"):
                raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
            reject_pin_action_mutation(message)
            if (message.get("contact_card")
                    or poll_record_for_message(message, self._state.poll_records) is not None
                    or call_message_payload(message.get("call_action")) is not None):
                raise ServiceError(ErrorCode.MESSAGE_EDIT_DENIED)
            if not new_text.strip():
                raise ServiceError(ErrorCode.EMPTY_MESSAGE)
            formatting = message_formatting(new_text, formatting)
            scheduled = bool(message.get("scheduled"))
            with self._save_message_mutation(conversation, message, business_edit=not scheduled):
                message["text"] = new_text
                if formatting is None:
                    message.pop("formatting", None)
                else:
                    message["formatting"] = formatting
                if not scheduled:
                    message["edited"] = True
                    initialize_mentions(
                        conversation, message, self._state.users,
                        self._visible_history(conversation, actor_user_id), editing=True,
                    )
                    self._record_change(
                        conversation, kind="message_edited", message_id=message_id,
                        sender_user_id=actor_user_id, text=new_text,
                        formatting=formatting,
                    )
            if scheduled:
                self._schedule_revision += 1
            return MessageEditedPayload(
                conversation_id=conversation_id,
                message_id=message_id,
                text=new_text,
                sender_user_id=actor_user_id,
                scheduled=scheduled,
                formatting=formatting,
            )

    def delete_message(
        self,
        *,
        conversation_id: str,
        actor_user_id: str,
        message_id: str,
    ) -> MessageDeletedPayload:
        with self._membership_lock, self._delivery_lock:
            conversation = self.require_post_management(conversation_id, actor_user_id)
            message = self._find_visible_message(conversation, message_id, actor_user_id, allow_schedule=True)
            if (message["sender_user_id"] != actor_user_id and conversation.effective_peer_kind != "channel"
                    and not call_message_participant(self._state, conversation, message, actor_user_id)):
                raise ServiceError(ErrorCode.MESSAGE_DELETE_DENIED)
            if message.get("deleted"):
                raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
            scheduled = bool(message.get("scheduled"))
            previous, orphaned = self._detach_message_attachments(
                message, poll_attachment_ids(message),
            )
            try:
                with self._save_message_mutation(
                        conversation, message, business_delete=not scheduled, deletion_actor=actor_user_id):
                    message["deleted"] = True
                    message["text"] = ""
                    message.pop("contact_card", None)
                    message.pop("call_action", None)
                    message.pop("formatting", None)
                    if not scheduled:
                        self._record_change(
                            conversation, kind="message_deleted", message_id=message_id, sender_user_id=actor_user_id,
                        )
            except ServiceError:
                self._state.attachments.update(previous)
                raise
            for key in orphaned:
                self._discard_attachment_blob(key)
            if scheduled:
                self._schedule_revision += 1
            return MessageDeletedPayload(
                conversation_id=conversation_id,
                message_id=message_id,
                sender_user_id=actor_user_id,
                scheduled=scheduled,
            )

    def delete_messages(self, *, conversation_id: str, actor_user_id: str,
                        message_ids: list[str], for_everyone: bool,
                        request_id: str,
                        _receipt_scope: Callable[[], AbstractContextManager[None]] | None = None,
                        _received_sender_user_id: str | None = None,
                        ) -> MessageDeleteBatchResponsePayload:
        def valid_identifier(value: object) -> bool:
            if not isinstance(value, str) or not value or "\0" in value:
                return False
            try:
                return len(value.encode("utf-8")) <= 256
            except UnicodeError:
                return False

        if (not valid_identifier(conversation_id) or type(for_everyone) is not bool
                or not isinstance(message_ids, list) or not 1 <= len(message_ids) <= 100
                or any(not valid_identifier(value) for value in message_ids)
                or len(set(message_ids)) != len(message_ids)
                or not isinstance(request_id, str)
                or re.fullmatch(r"[0-9a-f]{32}", request_id) is None):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose valid messages to delete.")
        if (_received_sender_user_id is not None
                and (not valid_identifier(_received_sender_user_id) or not for_everyone
                     or _receipt_scope is None)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        fingerprint = self._deletion_receipts.fingerprint(conversation_id, message_ids, for_everyone)
        result = MessageDeleteBatchResponsePayload(
            conversation_id, list(message_ids), for_everyone, request_id,
        )
        # Keep the same ordering as other chat mutations. Account-owned receipts
        # share the existing account-settings lock; all durable snapshots wait
        # until the message/view/receipt transaction has saved or rolled back.
        with self._membership_lock, self._delivery_lock, self._state.account_settings_lock:
            with self._state.persistence_guard(), ExitStack() as bot_deletions:
                conversation = self._require_participant(conversation_id, actor_user_id)
                received_scope = _received_sender_user_id is not None
                if (received_scope and (conversation.effective_peer_kind != "user"
                        or len(conversation.participant_user_ids) != 2
                        or _received_sender_user_id == actor_user_id
                        or _received_sender_user_id not in conversation.participant_user_ids)):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                now_ms = self._now_ms()
                if (_receipt_scope is None
                        and self._deletion_receipts.replayed(actor_user_id, request_id, fingerprint, now_ms)):
                    return result
                if for_everyone:
                    self.require_post_management(conversation_id, actor_user_id)
                elif conversation.effective_peer_kind not in ("user", "group"):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                messages = [self._find_message(conversation, identifier) for identifier in message_ids]
                for message in messages:
                    if message.get("scheduled"):
                        raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
                    if (received_scope and (message["sender_user_id"] != _received_sender_user_id
                            or message.get("deleted") or message.get("call_action") is not None
                            or message.get("pin_action") is not None)):
                        raise ServiceError(ErrorCode.MESSAGE_DELETE_DENIED)
                    if (for_everyone and message["sender_user_id"] != actor_user_id and not received_scope
                            and conversation.effective_peer_kind != "channel"
                            and not call_message_participant(self._state, conversation, message, actor_user_id)):
                        raise ServiceError(ErrorCode.MESSAGE_DELETE_DENIED)
                sequence, changes = conversation.change_seq, list(conversation.changes)
                previous_messages = [(message, dict(message)) for message in messages]
                key = (actor_user_id, conversation_id)
                previous_view = self._state.history_views.get(key)
                attachment_ids = {
                    identifier for message in messages for identifier in message_attachment_ids(message)
                } if for_everyone else set()
                previous_attachments = {
                    identifier: self._state.attachments[identifier]
                    for identifier in attachment_ids if identifier in self._state.attachments
                }
                orphaned = []
                if self._stage_business_bot_message_deletions is not None:
                    bot_deletions.enter_context(self._stage_business_bot_message_deletions(
                        conversation, messages, actor_user_id, for_everyone))
                # Receipt changes snapshot account features, including staged Bot references.
                receipt = self._deletion_receipts.prepare(
                    actor_user_id, request_id, fingerprint, now_ms,
                ) if _receipt_scope is None else None
                try:
                    if for_everyone:
                        selected_ids = set(message_ids)
                        conversation.changes = [
                            change for change in conversation.changes
                            if change.get("message_id") not in selected_ids
                        ]
                        for message in messages:
                            identifier = message["message_id"]
                            sender = message["sender_user_id"]
                            created_at_ms = message.get("created_at_ms", 0)
                            message.clear()
                            message.update(
                                message_id=identifier, sender_user_id=sender,
                                created_at_ms=created_at_ms, text="", deleted=True,
                            )
                            self._record_change(
                                conversation, kind="message_deleted",
                                message_id=message["message_id"], sender_user_id=actor_user_id,
                            )
                        locations = self._retained_attachment_locations(attachment_ids)
                        for identifier, record in previous_attachments.items():
                            if identifier not in locations:
                                self._state.attachments.pop(identifier, None)
                                orphaned.append(record.storage_key)
                            elif record.conversation_id not in locations[identifier]:
                                self._state.attachments[identifier] = replace(
                                    record, conversation_id=min(locations[identifier]),
                                )
                    else:
                        hidden = previous_view.hidden_message_ids if previous_view else set()
                        self._state.history_views[key] = ConversationHistoryView(
                            actor_user_id, conversation_id, conversation.change_seq + 1,
                            bool(previous_view and previous_view.hidden_from_list),
                            hidden | set(message_ids),
                        )
                        self._record_change(conversation, kind="conversation_updated")
                    if receipt is not None:
                        self._deletion_receipts.apply(actor_user_id, receipt)
                    with _receipt_scope() if _receipt_scope is not None else nullcontext():
                        self._state.save_runtime_state()
                except Exception:
                    for message, previous in previous_messages:
                        message.clear()
                        message.update(previous)
                    conversation.change_seq, conversation.changes = sequence, changes
                    if previous_view is None:
                        self._state.history_views.pop(key, None)
                    else:
                        self._state.history_views[key] = previous_view
                    self._state.attachments.update(previous_attachments)
                    if receipt is not None:
                        self._deletion_receipts.rollback(actor_user_id, receipt)
                    raise ServiceError(
                        ErrorCode.UNKNOWN, "Could not delete the selected messages. Try again.",
                    ) from None
        for storage_key in orphaned:
            self._discard_attachment_blob(storage_key)
        return result

    @contextmanager
    def _save_message_mutation(self, conversation: ConversationRecord, message: dict, *,
                               business_edit: bool = False, business_delete: bool = False,
                               deletion_actor: str = ""):
        with self._state.persistence_guard():
            previous = dict(message)
            sequence, changes = conversation.change_seq, list(conversation.changes)
            try:
                with (self._stage_business_bot_message_deletions(conversation, [message], deletion_actor, True)
                      if business_delete and self._stage_business_bot_message_deletions is not None
                      else nullcontext()):
                    yield
                    with (self._stage_business_bot_message_edit(conversation, previous, message)
                          if business_edit and self._stage_business_bot_message_edit is not None else nullcontext()):
                        self._state.save_runtime_state()
            except Exception:
                message.clear()
                message.update(previous)
                conversation.change_seq, conversation.changes = sequence, changes
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the message change. Try again.") from None

    def forward_message(
        self,
        *,
        source_conversation_id: str,
        source_message_id: str,
        target_conversation_id: str,
        actor_user_id: str,
        drop_author: bool = False,
        drop_media_captions: bool = False,
        silent: bool = False,
        scheduled_at_ms: int = 0,
    ) -> MessageDeliverPayload:
        delivery, _ = self._forward_message(
            source_conversation_id=source_conversation_id,
            source_message_id=source_message_id,
            target_conversation_id=target_conversation_id,
            actor_user_id=actor_user_id,
            drop_author=drop_author,
            drop_media_captions=drop_media_captions,
            request_id="",
            silent=silent,
            scheduled_at_ms=scheduled_at_ms,
        )
        return delivery

    def forward_message_once(
        self,
        *,
        request_id: str,
        source_conversation_id: str,
        source_message_id: str,
        target_conversation_id: str,
        actor_user_id: str,
        drop_author: bool = False,
        drop_media_captions: bool = False,
        silent: bool = False,
        scheduled_at_ms: int = 0,
    ) -> tuple[MessageDeliverPayload, bool]:
        if not validate_send_request_id(request_id):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "A forwarding operation identifier is required.")
        return self._forward_message(
            source_conversation_id=source_conversation_id,
            source_message_id=source_message_id,
            target_conversation_id=target_conversation_id,
            actor_user_id=actor_user_id,
            drop_author=drop_author,
            drop_media_captions=drop_media_captions,
            request_id=request_id,
            silent=silent,
            scheduled_at_ms=scheduled_at_ms,
        )

    def forward_photo_album_once(
        self,
        *,
        source_conversation_id: str,
        source_message_ids: list[str],
        target_conversation_id: str,
        actor_user_id: str,
        request_id: str,
        drop_author: bool = False,
        drop_media_captions: bool = False,
        silent: bool = False,
        scheduled_at_ms: int = 0,
    ) -> tuple[list[str], list[MessageDeliverPayload], bool]:
        return self._forward_album_once(
            source_conversation_id=source_conversation_id, source_message_ids=source_message_ids,
            target_conversation_id=target_conversation_id, actor_user_id=actor_user_id,
            request_id=request_id, drop_author=drop_author, drop_media_captions=drop_media_captions,
            silent=silent, scheduled_at_ms=scheduled_at_ms, media_album=False,
        )

    def forward_media_album_once(
        self,
        *,
        source_conversation_id: str,
        source_message_ids: list[str],
        target_conversation_id: str,
        actor_user_id: str,
        request_id: str,
        drop_author: bool = False,
        drop_media_captions: bool = False,
        silent: bool = False,
        scheduled_at_ms: int = 0,
    ) -> tuple[list[str], list[MessageDeliverPayload], bool]:
        return self._forward_album_once(
            source_conversation_id=source_conversation_id, source_message_ids=source_message_ids,
            target_conversation_id=target_conversation_id, actor_user_id=actor_user_id,
            request_id=request_id, drop_author=drop_author, drop_media_captions=drop_media_captions,
            silent=silent, scheduled_at_ms=scheduled_at_ms, media_album=True,
        )

    def _forward_album_once(
        self,
        *,
        source_conversation_id: str,
        source_message_ids: list[str],
        target_conversation_id: str,
        actor_user_id: str,
        request_id: str,
        drop_author: bool = False,
        drop_media_captions: bool = False,
        silent: bool = False,
        scheduled_at_ms: int = 0,
        media_album: bool = False,
    ) -> tuple[list[str], list[MessageDeliverPayload], bool]:
        request_id = validate_send_request_id(request_id)
        if (not request_id
                or not all(isinstance(value, str) and value and len(value) <= 128 and "\0" not in value
                           for value in (source_conversation_id, target_conversation_id, actor_user_id))
                or type(source_message_ids) is not list or not 2 <= len(source_message_ids) <= MEDIA_GROUP_MAX_ITEMS
                or any(not isinstance(value, str) or not value or len(value) > 256 or "\0" in value
                       for value in source_message_ids)
                or len(set(source_message_ids)) != len(source_message_ids)
                or type(drop_author) is not bool or type(drop_media_captions) is not bool
                or type(silent) is not bool
                or type(scheduled_at_ms) is not int or not 0 <= scheduled_at_ms <= 253_402_300_799_999
                or (drop_media_captions and not drop_author)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose an ordered photo album and valid forwarding options.")
        original_intent = {
            "kind": "media_album_forward" if media_album else "photo_album_forward",
            "source_conversation_id": source_conversation_id,
            "source_message_ids": source_message_ids, "target_conversation_id": target_conversation_id,
            "drop_author": drop_author, "drop_media_captions": drop_media_captions,
        }
        if silent:
            original_intent["silent"] = True
        if scheduled_at_ms:
            original_intent["scheduled_at_ms"] = scheduled_at_ms
        fingerprint = intent_fingerprint(original_intent)
        with self.message_mutation():
            previous = self._state.message_send_receipts.get((actor_user_id, request_id))
            target = (self._require_participant(target_conversation_id, actor_user_id) if previous
                      else self.require_message_delivery(target_conversation_id, actor_user_id))
            if previous is not None:
                if (previous.user_id != actor_user_id or previous.request_id != request_id
                        or previous.conversation_id != target_conversation_id or previous.fingerprint != fingerprint
                        or len(previous.message_ids) != len(source_message_ids)
                        or previous.message_id != previous.message_ids[0]):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                       "This forwarding operation was already used for another intent.")
                current = []
                for identifier in previous.message_ids:
                    try:
                        message = self._find_visible_message(
                            target, identifier, actor_user_id, allow_schedule=bool(scheduled_at_ms),
                        )
                    except ServiceError as error:
                        if error.code != ErrorCode.UNKNOWN_MESSAGE:
                            raise
                        continue
                    if (message.get("sender_user_id") != actor_user_id
                            or (not message.get("deleted") and message.get("send_request_id") != request_id)):
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "The stored album identity does not match.")
                    if not message.get("deleted"):
                        current.append(self._message_delivery(target_conversation_id, message))
                return list(previous.message_ids), current, True
            if scheduled_at_ms and scheduled_at_ms <= self._now_ms():
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a future forwarding time.")
            source = self._require_participant(source_conversation_id, actor_user_id)
            originals = [self._find_visible_message(source, identifier, actor_user_id)
                         for identifier in source_message_ids]
            positions = {message["message_id"]: index for index, message in enumerate(source.messages)}
            order = [positions[identifier] for identifier in source_message_ids]
            group = optional_media_group_id(originals[0].get("grouped_id", ""))
            if not group or order != sorted(order):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose photos in their original album order.")
            video_count = 0
            for message in originals:
                if message.get("deleted"):
                    raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
                filename, mime_type, size_bytes = self._attachment_meta(message)
                if media_album and mime_type == "video/mp4":
                    document = validate_document_media(message.get("document_media"), mime_type)
                    if (document["kind"] != "regular" or not document["width"]
                            or not document["height"] or not document["duration_ms"]
                            or size_bytes <= 0 or size_bytes > MAX_CHUNKED_UPLOAD_BYTES):
                        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                    video_count += 1
                else:
                    validate_photo_metadata(filename, mime_type, size_bytes)
                    if media_album and message.get("document_media") is not None:
                        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                if (message.get("scheduled") or message.get("grouped_id") != group
                        or (not media_album and message.get("document_media"))
                        or not message.get("attachment_id")
                        or any(message.get(name) for name in (
                            "contact_card", "poll", "checklist", "call_action", "pin_action"))):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose visible photos from one album.")
            if media_album and not video_count:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            destination_group = optional_media_group_id(new_media_group_id())
            if (not destination_group or destination_group == group
                    or any(message.get("grouped_id") == destination_group for message in target.messages)):
                raise ServiceError(ErrorCode.UNKNOWN, "The forwarded photo group could not be created.")
            now = self._now_ms()
            messages = []
            for identifier in source_message_ids:
                message = self._prepare_forward_message(
                    source_conversation_id, identifier, target, actor_user_id, drop_author, drop_media_captions,
                )
                message.update(
                    grouped_id=destination_group,
                    created_at_ms=scheduled_at_ms or now,
                    send_request_id=request_id,
                )
                if silent:
                    message["silent"] = True
                if scheduled_at_ms:
                    message.update(scheduled=True, scheduled_at_ms=scheduled_at_ms)
                messages.append(message)
            identifiers = tuple(message["message_id"] for message in messages)
            receipt = MessageSendReceipt(
                actor_user_id, request_id, target_conversation_id, identifiers[0], fingerprint, identifiers,
            )
            self._commit_new_messages(
                target, messages, now, forward_source=(source_conversation_id, source_message_ids[0]),
                additional_forward_sources=tuple((source_conversation_id, identifier)
                                                 for identifier in source_message_ids[1:]),
                send_receipt=receipt,
            )
            return list(identifiers), [self._message_delivery(target_conversation_id, message)
                                       for message in messages], False

    def _forward_message(
        self,
        *,
        source_conversation_id: str,
        source_message_id: str,
        target_conversation_id: str,
        actor_user_id: str,
        drop_author: bool,
        drop_media_captions: bool,
        request_id: str,
        silent: bool,
        scheduled_at_ms: int,
    ) -> tuple[MessageDeliverPayload, bool]:
        identifiers = (source_conversation_id, source_message_id, target_conversation_id, actor_user_id)
        if (not all(isinstance(value, str) and value and len(value) <= 256 and "\0" not in value
                    for value in identifiers)
                or type(drop_author) is not bool or type(drop_media_captions) is not bool
                or type(silent) is not bool
                or type(scheduled_at_ms) is not int or not 0 <= scheduled_at_ms <= 253_402_300_799_999
                or (drop_media_captions and not drop_author)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose valid forwarding options.")
        fingerprint = forward_intent_fingerprint(
            source_conversation_id, source_message_id, target_conversation_id,
            drop_author, drop_media_captions, silent, scheduled_at_ms,
        )
        with self.message_mutation():
            key = (actor_user_id, request_id)
            previous = self._state.message_send_receipts.get(key) if request_id else None
            target = (self._require_participant(target_conversation_id, actor_user_id) if previous
                      else self.require_message_delivery(target_conversation_id, actor_user_id))
            if previous:
                message = self._receipt_message(
                    previous, target, actor_user_id, request_id, fingerprint,
                    allow_schedule=bool(scheduled_at_ms),
                    conflict_message="This forwarding operation was already used for another intent.",
                )
                return self._message_delivery(target_conversation_id, message), True
            now_ms = self._now_ms()
            if scheduled_at_ms and scheduled_at_ms <= now_ms:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a future forwarding time.")
            message = self._prepare_forward_message(
                source_conversation_id, source_message_id, target, actor_user_id,
                drop_author, drop_media_captions,
            )
            receipt = None
            if silent:
                message["silent"] = True
            if scheduled_at_ms:
                message.update(scheduled=True, scheduled_at_ms=scheduled_at_ms, created_at_ms=scheduled_at_ms)
            if request_id:
                message["send_request_id"] = request_id
                receipt = MessageSendReceipt(
                    actor_user_id, request_id, target_conversation_id, message["message_id"], fingerprint,
                )
            self._commit_new_messages(
                target, [message], now_ms if scheduled_at_ms else int(message["created_at_ms"]),
                forward_source=(source_conversation_id, source_message_id), send_receipt=receipt,
            )
            return self._message_delivery(target_conversation_id, message), False

    def _prepare_forward_message(
        self,
        source_conversation_id: str,
        source_message_id: str,
        target: ConversationRecord,
        actor_user_id: str,
        drop_author: bool,
        drop_media_captions: bool,
    ) -> dict:
        source_conversation = self._require_participant(source_conversation_id, actor_user_id)
        source = self._find_visible_message(source_conversation, source_message_id, actor_user_id)
        if source.get("deleted"):
            raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
        reject_pin_action_mutation(source)
        if call_message_payload(source.get("call_action")) is not None:
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Call messages cannot be forwarded.")
        if source.get("checklist") and target.effective_peer_kind == "channel":
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED,
                               "Checklists cannot be forwarded to a channel.")
        poll_record = poll_record_for_message(source, self._state.poll_records)
        if (poll_record is not None and poll_record.data.get("public_votes")
                and target.effective_peer_kind == "channel"):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED,
                               "Public-vote polls cannot be forwarded to a channel.")
        text = str(source.get("text", ""))
        if not text.strip() and not source.get("attachment_id"):
            raise ServiceError(ErrorCode.EMPTY_MESSAGE)
        attribution = {} if drop_author else self._forward_attribution(
            source, source_conversation_id, source_message_id, actor_user_id,
        )
        remove_caption = (drop_media_captions and bool(source.get("attachment_id"))
                          and poll_record is None)
        message = {
            "message_id": self._allocate_message_id(target),
            "sender_user_id": actor_user_id,
            "text": "" if remove_caption else text,
            "created_at_ms": self._now_ms(),
            **attribution,
        }
        if source.get("attachment_id"):
            message["attachment_id"] = str(source["attachment_id"])
            if source.get("document_media"):
                message["document_media"] = source["document_media"]
        if poll_record is not None:
            message["poll_id"] = poll_record.poll_id
            message["poll"] = poll_record.data
            message["poll_forwarded"] = True
        if source.get("checklist"):
            checklist = deepcopy(source["checklist"])
            checklist["revision"] = 1
            message["checklist"] = checklist
        if source.get("contact_card"):
            message["contact_card"] = dict(source["contact_card"])
        if source.get("formatting") and not remove_caption:
            message["formatting"] = source["formatting"]
        if target.effective_peer_kind == "user" and target.participant_user_ids == [actor_user_id]:
            # Private grouping describes the immediate Saved source, not public attribution.
            origin_fields = ("saved_source_conversation_id", "saved_source_message_id")
            if source_conversation is not target:
                message["saved_source_conversation_id"] = source_conversation_id
                message["saved_source_message_id"] = source_message_id
            elif all(isinstance(source.get(name), str) and source[name] for name in origin_fields):
                message.update((name, source[name]) for name in origin_fields)
        return message

    def _message_delivery(self, conversation_id: str, message: dict) -> MessageDeliverPayload:
        filename, mime_type, size_bytes = self._attachment_meta(message)
        return MessageDeliverPayload(
            conversation_id=conversation_id,
            message_id=message["message_id"],
            grouped_id=optional_media_group_id(message.get("grouped_id", "")),
            sender_user_id=message["sender_user_id"],
            business_bot=stored_bot_author(message.get("business_bot")),
            text=message["text"],
            created_at_ms=int(message.get("created_at_ms", 0)),
            reply_to_message_id=message.get("reply_to_message_id", ""),
            silent=bool(message.get("silent", False)),
            scheduled_at_ms=int(message.get("scheduled_at_ms", 0)),
            scheduled=bool(message.get("scheduled", False)),
            schedule_repeat_period=int(message.get("schedule_repeat_period", 0))
            if message.get("scheduled") else 0,
            attachment_id=str(message.get("attachment_id", "")),
            filename=filename,
            mime_type=mime_type,
            size_bytes=size_bytes,
            contact_card=self._contact_card(message),
            poll=self._poll_descriptor(message, message["sender_user_id"], conversation_id),
            checklist=self._checklist_descriptor(message),
            formatting=message.get("formatting"),
            document_media=message.get("document_media"),
            media_unread=media_unread(
                self._state.conversations[conversation_id], message, message["sender_user_id"],
            ),
            **{name: str(message[name]) for name in (
                "forwarded_from_conversation_id", "forwarded_from_message_id",
                "forwarded_from_sender_user_id", "forwarded_from_name",
            ) if message.get(name)},
        )

    def _forward_attribution(self, source: dict, conversation: str, message: str, actor: str) -> dict:
        if name := source.get("forwarded_from_name"):
            return {"forwarded_from_name": name}
        author = source.get("forwarded_from_sender_user_id") or source["sender_user_id"]
        account = self._state.users.get(author)
        if account is None:
            return {"forwarded_from_name": "Deleted account"}
        blocked = any(entry.target_user_id == actor for entry in self._state.blocked_users.get(author, ()))
        if author != actor and (blocked or not self.forward_privacy.shares(author, actor)):
            return {"forwarded_from_name": account.public_display_name}
        return {
            "forwarded_from_conversation_id": source.get("forwarded_from_conversation_id") or conversation,
            "forwarded_from_message_id": source.get("forwarded_from_message_id") or message,
            "forwarded_from_sender_user_id": author,
        }

    def toggle_reaction(
        self,
        *,
        conversation_id: str,
        actor_user_id: str,
        message_id: str,
        emoji: str,
        activity_changes: list[tuple[str, list[dict]]] | None = None,
    ) -> MessageReactionUpdatedPayload:
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor_user_id)
            message = self._find_visible_message(conversation, message_id, actor_user_id)
            if message.get("deleted"):
                raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
            reject_pin_action_mutation(message)
            if call_message_payload(message.get("call_action")) is not None:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Reactions are not available for call messages.")
            emoji = emoji.strip()
            if not emoji or len(emoji) > 16:
                raise ServiceError(ErrorCode.EMPTY_MESSAGE)
            existing = message.get("reactions", {})
            reactions = dict(existing) if isinstance(existing, dict) else {}
            previous_users = reactions.get(emoji, [])
            users = list(previous_users) if isinstance(previous_users, list) else []
            if actor_user_id in users:
                users.remove(actor_user_id)
                if users:
                    reactions[emoji] = users
                else:
                    reactions.pop(emoji, None)
            else:
                users.append(actor_user_id)
                users.sort()
                reactions[emoji] = users
            # Keep the transaction's previous nested values intact until save succeeds.
            with self._save_message_mutation(conversation, message):
                message["reactions"] = reactions
                summary = self._reaction_summary(message)
                self._record_change(
                    conversation,
                    kind="message_reaction_updated",
                    message_id=message_id,
                    sender_user_id=actor_user_id,
                    reaction_summary=summary,
                )
                record_reaction(message, actor_user_id, emoji, conversation.change_seq, self.notification_activity.now_ms())
            if activity_changes is not None:
                activity_changes.append(self.notification_activity_updates(
                    conversation_id, message_id, actor_user_id, "reaction"))
        return MessageReactionUpdatedPayload(
            conversation_id=conversation_id,
            message_id=message_id,
            actor_user_id=actor_user_id,
            emoji=emoji,
            reaction_summary=summary,
        )

    @staticmethod
    def _activity_cursor(value: str) -> tuple[str, str, str, str] | None:
        if not value:
            return None
        if not isinstance(value, str) or len(value) > 4096:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        try:
            data = json.loads(base64.b64decode(value.encode("ascii"), altchars=b"-_", validate=True))
        except (ValueError, UnicodeError, binascii.Error):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD) from None
        if (not isinstance(data, list) or len(data) != 4
                or any(not isinstance(item, str) or not item or len(item) > 256 for item in data)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return tuple(data)

    def list_notification_activity(self, actor: str, cursor: str = "", limit: int = 100) -> dict:
        if type(limit) is not int or not 1 <= limit <= 100 or not isinstance(cursor, str):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        boundary = self._activity_cursor(cursor)
        with self._membership_lock, self._delivery_lock:
            if actor not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            rows = []
            for conversation in self._state.conversations.values():
                if not self.conversation_visible(actor, conversation.conversation_id):
                    continue
                for message in self._visible_history(conversation, actor):
                    if message.get("sender_user_id") != actor:
                        continue
                    for record in activity_records(message):
                        key = (conversation.conversation_id, message["message_id"], record.kind, record.actor_user_id)
                        if boundary is not None and key <= boundary:
                            continue
                        rows.append((key, conversation, message, record))
            rows.sort(key=lambda item: item[0])
            items = []
            page_size_bytes = 0
            last_key = None
            more = False
            for key, conversation, message, record in rows:
                projected = self.notification_activity.project(actor, conversation, message, record)
                if projected is None:
                    continue
                size_bytes = len(json.dumps(projected, ensure_ascii=True).encode("ascii"))
                if len(items) == limit or (items and page_size_bytes + size_bytes > 512 * 1024):
                    more = True
                    break
                items.append(projected)
                page_size_bytes += size_bytes
                last_key = key
            next_cursor = (base64.urlsafe_b64encode(json.dumps(last_key).encode()).decode()
                           if more and last_key is not None else "")
            return {"items": items, "next_cursor": next_cursor}

    def notification_activity_updates(self, conversation_id: str, message_id: str,
                                      actor: str, kind: str) -> tuple[str, list[dict]]:
        with self._membership_lock, self._delivery_lock:
            conversation = self._state.conversations.get(conversation_id)
            if conversation is None:
                return "", []
            message = next((item for item in conversation.messages if item["message_id"] == message_id), None)
            if message is None:
                return "", []
            owner = message.get("sender_user_id", "")
            if not self.conversation_visible(owner, conversation_id):
                return "", []
            hidden = self.hidden_message_ids(conversation_id, owner)
            if message_id in hidden:
                return "", []
            items = []
            for record in activity_records(message):
                if record.kind == kind and record.actor_user_id == actor:
                    projected = self.notification_activity.project(owner, conversation, message, record, notify=True)
                    if projected is not None:
                        items.append(projected)
            return owner, items

    def get_notification_activity(self, actor: str, conversation_id: str, message_id: str,
                                  event_id: str) -> dict:
        if (not isinstance(conversation_id, str) or not 1 <= len(conversation_id) <= 256
                or not isinstance(message_id, str) or not 1 <= len(message_id) <= 256
                or not isinstance(event_id, str) or not 1 <= len(event_id) <= 128):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor)
            message = self._find_visible_message(conversation, message_id, actor)
            if message.get("sender_user_id") != actor:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            items = [self.notification_activity.project(actor, conversation, message, item)
                     for item in activity_records(message) if item.event_id == event_id]
            return {"items": [item for item in items if item is not None], "next_cursor": ""}

    def read_notification_activity(self, actor: str, conversation_id: str, message_id: str,
                                   event_ids: list[str]) -> dict:
        if (not isinstance(conversation_id, str) or not 1 <= len(conversation_id) <= 256
                or not isinstance(message_id, str) or not 1 <= len(message_id) <= 256
                or not isinstance(event_ids, list) or not 1 <= len(event_ids) <= 100
                or any(not isinstance(item, str) or not 1 <= len(item) <= 128 for item in event_ids)
                or len(set(event_ids)) != len(event_ids)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor)
            message = self._find_visible_message(conversation, message_id, actor)
            if message.get("sender_user_id") != actor:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if message.get("deleted") or message.get("scheduled"):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            selected = [item for item in activity_records(message) if item.unread and item.event_id in event_ids]
            if not selected:
                return {"items": [], "next_cursor": ""}
            with self._save_message_mutation(conversation, message):
                self._record_change(conversation, kind="message_reaction_updated", message_id=message_id,
                                    sender_user_id=actor, reaction_summary=self._reaction_summary(message))
                for item in selected:
                    replace_activity(message, replace(item, version=conversation.change_seq,
                                                     unread=False, attention=False))
            wanted = {item.event_id for item in selected}
            items = [self.notification_activity.project(actor, conversation, message, item)
                     for item in activity_records(message) if item.event_id in wanted]
            return {"items": [item for item in items if item is not None], "next_cursor": ""}

    def _require_pin_management(self, conversation_id: str, actor: str) -> ConversationRecord:
        # The caller owns membership and delivery locks.
        conversation = self.require_post_management(conversation_id, actor)
        if (conversation.effective_peer_kind == "group"
                and not self._group_policy(conversation).allowed & GroupPermission.PIN
                and self._role_of(conversation, actor) not in ("owner", "admin")):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
        return conversation

    def _require_pin_target(
        self, conversation_id: str, actor: str, message_id: str,
    ) -> tuple[ConversationRecord, dict]:
        conversation = self._require_pin_management(conversation_id, actor)
        message = self._find_visible_message(conversation, message_id, actor)
        if message.get("deleted"):
            raise ServiceError(ErrorCode.MESSAGE_ALREADY_DELETED)
        if call_message_payload(message.get("call_action")) is not None:
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Call messages cannot be pinned.")
        reject_pin_action_mutation(message)
        return conversation, message

    def message_pins(
        self, *, actor_user_id: str, query: MessagePinsRequestPayload,
    ) -> MessagePinsResponsePayload:
        self.release_due_scheduled()
        self.expire_messages()
        with self.message_mutation():
            conversation = self._require_participant(query.conversation_id, actor_user_id)
            can_manage = True
            try:
                self._require_pin_management(query.conversation_id, actor_user_id)
            except ServiceError as exc:
                if exc.code not in (
                    ErrorCode.CONVERSATION_PERMISSION_DENIED, ErrorCode.CHANNEL_POST_FORBIDDEN,
                ):
                    raise
                can_manage = False
            page = pinned_messages_page(
                conversation, actor_user_id, self._visible_history(conversation, actor_user_id),
                **{key: value for key, value in asdict(query).items() if key != "conversation_id"},
            )
            rows = list(page.messages)
            if page.selected and page.selected not in rows:
                rows.append(page.selected)
            descriptor = self._descriptor(conversation, viewer_user_id=actor_user_id, messages=rows)
            descriptors = {message.message_id: message for message in descriptor.messages}
            target = page.target
            target_can_pin = bool(
                can_manage and target and not target.get("deleted")
                and not target.get("call_action") and not target.get("pin_action")
            )
            return MessagePinsResponsePayload(
                query, replace(descriptor, messages=[descriptors[row["message_id"]] for row in page.messages]),
                page.count, page.matched_count, page.start_index, page.selected_index,
                descriptors[page.selected["message_id"]] if page.selected else None,
                page.top_message_id, page.oldest_message_id,
                page.next_before_message_id, page.next_after_message_id,
                page.state_token, page.page_token, can_manage, target_can_pin,
                bool(target and pinned_for_viewer(conversation, target, actor_user_id)),
                page.target_is_old,
            )

    def clear_message_pins(
        self, *, conversation_id: str, actor_user_id: str, expected_token: str, expected_count: int,
    ) -> tuple[MessagePinsClearResponsePayload, list[tuple[MessagePinUpdatedPayload, bool]]]:
        self.release_due_scheduled()
        self.expire_messages()
        with self.message_mutation():
            conversation = self._require_pin_management(conversation_id, actor_user_id)
            visible = self._visible_history(conversation, actor_user_id)
            page = pinned_messages_page(conversation, actor_user_id, visible)
            if page.count and (page.state_token != expected_token or page.count != expected_count):
                raise ServiceError(ErrorCode.MESSAGE_PINS_CONFLICT)
            targets = [row for row in visible if pinned_for_viewer(conversation, row, actor_user_id)]
            previous = [(row, dict(row)) for row in targets]
            sequence, changes = conversation.change_seq, list(conversation.changes)
            events: list[tuple[MessagePinUpdatedPayload, bool]] = []
            try:
                for row in targets:
                    own_only = is_private_pin_peer(conversation) and not any(
                        user != actor_user_id and pinned_for_viewer(conversation, row, user)
                        for user in conversation.participant_user_ids
                    )
                    update = pin_update(conversation, row, actor_user_id, False, False)
                    if update is None:
                        continue
                    apply_pin_update(row, update)
                    self._record_change(
                        conversation, kind="message_pin_updated", message_id=row["message_id"],
                        sender_user_id=actor_user_id, pinned=False,
                        pin_owner_user_id=actor_user_id if own_only else "",
                    )
                    events.append((MessagePinUpdatedPayload(
                        conversation_id, row["message_id"], actor_user_id, False,
                    ), own_only))
                if events:
                    self._state.save_runtime_state()
            except Exception:
                for row, original in previous:
                    row.clear()
                    row.update(original)
                conversation.change_seq, conversation.changes = sequence, changes
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the pinned messages. Try again.") from None
            empty = pinned_messages_page(conversation, actor_user_id, visible)
            return MessagePinsClearResponsePayload(
                conversation_id, expected_token, len(events), empty.count, empty.state_token,
                conversation.change_seq,
            ), events

    def set_pin_notify(
        self, *, conversation_id: str, actor_user_id: str, message_id: str, notify_members: bool,
    ) -> tuple[MessagePinUpdatedPayload, MessageDeliverPayload | None]:
        if type(notify_members) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self.message_mutation():
            conversation, target = self._require_pin_target(conversation_id, actor_user_id, message_id)
            if conversation.effective_peer_kind != "group":
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Pin notifications require a group.")
            result = MessagePinUpdatedPayload(conversation_id, message_id, actor_user_id, True)
            update = pin_update(conversation, target, actor_user_id, True, False)
            if update is None:
                return result, None
            now_ms = self._now_ms()
            action = PinMessageActionPayload(message_id, notify_members)
            event = {
                "message_id": self._allocate_message_id(conversation),
                "sender_user_id": actor_user_id, "text": "Pinned a message",
                "created_at_ms": now_ms, "reply_to_message_id": message_id,
                "silent": not notify_members, "pin_action": asdict(action),
            }
            initialize_mentions(conversation, event, self._state.users, ())
            if conversation.auto_delete_seconds:
                event["expires_at_ms"] = now_ms + conversation.auto_delete_seconds * 1000
            previous = dict(target)
            count, sequence = len(conversation.messages), conversation.change_seq
            changes = list(conversation.changes)
            preferences = (self._archive_service.incoming_message(
                conversation, actor_user_id, first=False, now_ms=now_ms,
            ) if self._archive_service is not None else nullcontext({}))
            try:
                with preferences as preference_changes, self._reveal_history(conversation) as reopened:
                    apply_pin_update(target, update)
                    conversation.messages.append(event)
                    self._record_change(
                        conversation, kind="message_pin_updated", message_id=message_id,
                        sender_user_id=actor_user_id, pinned=True,
                    )
                    self._record_change(
                        conversation, kind="message_deliver", message_id=event["message_id"],
                        sender_user_id=actor_user_id, text=event["text"],
                        reply_to_message_id=message_id, silent=not notify_members, pin_action=action,
                    )
                    self._state.save_runtime_state()
            except Exception:
                target.clear()
                target.update(previous)
                del conversation.messages[count:]
                conversation.change_seq, conversation.changes = sequence, changes
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the pin notification. Try again.") from None
            self._queue_expiration(conversation, event)
        if self._on_preference_change is not None:
            for user, value in preference_changes.items():
                self._on_preference_change(user, value)
        self._publish_history_reopened(conversation, reopened)
        return result, MessageDeliverPayload(
            conversation_id, event["message_id"], actor_user_id, event["text"], created_at_ms=now_ms,
            reply_to_message_id=message_id, silent=not notify_members, pin_action=action,
        )

    def set_pin(
        self,
        *,
        conversation_id: str,
        actor_user_id: str,
        message_id: str,
        pinned: bool,
        only_for_me: bool = False,
    ) -> MessagePinUpdatedPayload:
        if type(pinned) is not bool or type(only_for_me) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._membership_lock, self._delivery_lock:
            conversation, message = self._require_pin_target(conversation_id, actor_user_id, message_id)
            update = pin_update(conversation, message, actor_user_id, pinned, only_for_me)
            if update is not None:
                with self._save_message_mutation(conversation, message):
                    apply_pin_update(message, update)
                    self._record_change(
                        conversation, kind="message_pin_updated", message_id=message_id,
                        sender_user_id=actor_user_id, pinned=pinned,
                        pin_owner_user_id=actor_user_id if only_for_me else "",
                    )
            return MessagePinUpdatedPayload(
                conversation_id=conversation_id, message_id=message_id,
                actor_user_id=actor_user_id, pinned=pinned_for_viewer(conversation, message, actor_user_id),
            )

    def message_pin_states(
        self, conversation_id: str, viewer: str, message_ids: Iterable[str],
    ) -> dict[str, bool]:
        # Generic metadata updates can be built before a recipient is known.
        # Personalize from one current authorized snapshot, never owner lists on wire.
        with self._membership_lock, self._delivery_lock:
            conversation = self._state.conversations.get(conversation_id)
            if (conversation is None or viewer not in conversation.participant_user_ids
                    or not is_private_pin_peer(conversation)):
                return {}
            identifiers = set(message_ids)
            return {message["message_id"]: pinned_for_viewer(conversation, message, viewer)
                    for message in conversation.messages if message.get("message_id") in identifiers}

    def search_messages(
        self,
        *,
        user_id: str,
        query: str,
        conversation_id: str = "",
        limit: int = 50,
        offset: int = 0,
        archived_only: bool = False,
    ) -> tuple[list[MessageSearchResultDescriptor], int, bool]:
        if type(archived_only) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        needle = query.strip().casefold()
        if not needle:
            raise ServiceError(ErrorCode.EMPTY_MESSAGE)
        limit = max(1, min(limit, 100))
        offset = max(0, offset)
        matches: list[MessageSearchResultDescriptor] = []
        archived = self._state.archived_conversations.get(user_id, set())
        for conversation in self._state.conversations.values():
            if not self.conversation_visible(user_id, conversation.conversation_id):
                continue
            if archived_only and conversation.conversation_id not in archived:
                continue
            if conversation_id and conversation.conversation_id != conversation_id:
                continue
            for message in self._visible_history(conversation, user_id):
                if message.get("deleted"):
                    continue
                haystack = " ".join(
                    [
                        str(message.get("message_id", "")),
                        str(message.get("sender_user_id", "")),
                        str(message.get("text", "")),
                        str(message.get("attachment_id", "")),
                        self._attachment_meta(message)[0],
                    ]
                ).casefold()
                if needle not in haystack:
                    continue
                text = str(message.get("text", ""))
                snippet = text if len(text) <= 120 else text[:117] + "..."
                matches.append(
                    MessageSearchResultDescriptor(
                        conversation_id=conversation.conversation_id,
                        conversation_title=conversation.title,
                        message_id=str(message.get("message_id", "")),
                        grouped_id=optional_media_group_id(message.get("grouped_id", "")),
                        sender_user_id=str(message.get("sender_user_id", "")),
                        text=text,
                        created_at_ms=int(message.get("created_at_ms", 0)),
                        attachment_id=str(message.get("attachment_id", "")),
                        filename=self._attachment_meta(message)[0],
                        snippet=snippet or str(message.get("message_id", "")),
                    )
                )
        results = matches[offset: offset + limit]
        next_offset = offset + len(results)
        return results, next_offset, next_offset < len(matches)

    def shared_media_page(
        self,
        *,
        user_id: str,
        conversation_id: str,
        kind: str = "media",
        offset: int = 0,
        limit: int = 30,
    ) -> tuple[list[SharedMediaEntryDescriptor], int, bool]:
        conversation = self._require_participant(conversation_id, user_id)
        normalized_kind = kind.strip().casefold() or "media"
        offset = max(0, int(offset))
        limit = max(1, min(int(limit), 100))
        matches: list[SharedMediaEntryDescriptor] = []
        for message in self._visible_history(conversation, user_id):
            if message.get("deleted"):
                continue
            filename, mime_type, size_bytes = self._attachment_meta(message)
            text = str(message.get("text", ""))
            link = self._first_link(text)
            attachment_id = str(message.get("attachment_id", ""))
            if not self._shared_media_matches(
                normalized_kind,
                text=text,
                attachment_id=attachment_id,
                mime_type=mime_type,
                link=link,
                document_media=message.get("document_media"),
            ):
                continue
            matches.append(
                SharedMediaEntryDescriptor(
                    conversation_id=conversation.conversation_id,
                    message_id=str(message.get("message_id", "")),
                    sender_user_id=str(message.get("sender_user_id", "")),
                    text=text,
                    created_at_ms=int(message.get("created_at_ms", 0)),
                    attachment_id=attachment_id,
                    filename=filename,
                    mime_type=mime_type,
                    size_bytes=size_bytes,
                    link=link,
                )
            )
        page = matches[offset: offset + limit]
        next_offset = offset + len(page)
        return page, next_offset, next_offset < len(matches)

    def _find_visible_message(self, conversation: ConversationRecord, message_id: str, actor: str = "",
                              *, allow_schedule: bool = False) -> dict:
        message = self._find_message(conversation, message_id)
        if (message_id in self.hidden_message_ids(conversation.conversation_id, actor)
                or (message.get("scheduled") and (not allow_schedule or actor != message["sender_user_id"]))):
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
        return message

    def hidden_message_ids(self, conversation_id: str, user_id: str) -> set[str]:
        view = self._state.history_views.get((user_id, conversation_id))
        return view.hidden_message_ids if view is not None else set()

    def _visible_history(self, conversation: ConversationRecord, user_id: str) -> list[dict]:
        hidden = self.hidden_message_ids(conversation.conversation_id, user_id)
        return [message for message in conversation.messages
                if not message.get("scheduled") and message["message_id"] not in hidden]

    def conversation_visible(self, user_id: str, conversation_id: str) -> bool:
        conversation = self._state.conversations.get(conversation_id)
        if conversation is None or user_id not in conversation.participant_user_ids:
            return False
        view = self._state.history_views.get((user_id, conversation_id))
        return (view is None or not view.hidden_from_list
                or any(not message.get("deleted") for message in self._visible_history(conversation, user_id)))

    def conversation_history_snapshot(self, conversation_id: str, viewer: str) -> SavedMessagesHistoryUpdatedPayload:
        conversation = self._require_participant(conversation_id, viewer)
        if not self.conversation_visible(viewer, conversation_id):
            return SavedMessagesHistoryUpdatedPayload(conversation_id, True, None)
        page, before, more = self._message_history_page(conversation, limit=60, viewer_user_id=viewer)
        snapshot = self._descriptor(conversation, viewer_user_id=viewer, messages=page,
                                    next_before_message_id=before, has_more=more)
        snapshot.full_snapshot = True
        return SavedMessagesHistoryUpdatedPayload(conversation_id, False, snapshot)

    def account_archive_page(self, viewer: str, after: str) -> tuple[list[dict], str]:
        with self._membership_lock:
            records = sorted((identifier, conversation)
                             for identifier, conversation in self._state.conversations.copy().items()
                             if identifier > after and self.conversation_visible(viewer, identifier))
            page = [
                {"id": identifier, "title": self._viewer_title(conversation, viewer),
                 "kind": conversation.effective_peer_kind, "public": bool(conversation.channel_username)}
                for identifier, conversation in records[:50]
            ]
        return page, page[-1]["id"] if len(records) > len(page) else ""

    def _viewer_title(self, conversation: ConversationRecord, viewer: str) -> str:
        if conversation.title or not viewer or conversation.effective_peer_kind != "user":
            return conversation.title
        other = next((uid for uid in conversation.participant_user_ids if uid != viewer), None)
        user = self._state.users.get(other) if other else None
        return user.public_display_name if user is not None else "Saved Messages" if other is None else other

    def _find_message(self, conversation: ConversationRecord, message_id: str) -> dict:
        for message in conversation.messages:
            if message.get("message_id") == message_id:
                return message
        raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)

    def conversation_unread_state(
        self, conversation_id: str, user_id: str,
    ) -> ConversationUnreadStatePayload | None:
        with self._membership_lock, self._delivery_lock, self._state.persistence_guard():
            conversation = self._require_participant(conversation_id, user_id)
            if not self.conversation_visible(user_id, conversation_id):
                return None
            marker = conversation.read_markers.get(user_id, "")
            if marker in self.hidden_message_ids(conversation_id, user_id):
                marker = ""
            return ConversationUnreadStatePayload(
                conversation_id=conversation_id,
                user_id=user_id,
                unread_count=self._unread_count(conversation, user_id),
                version=conversation.change_seq,
                last_read_message_id=marker,
            )

    def _unread_count(self, conversation: ConversationRecord, user_id: str) -> int:
        hidden = self.hidden_message_ids(conversation.conversation_id, user_id)
        marker = conversation.read_markers.get(user_id, "")
        marker_index = next(
            (index for index, message in enumerate(conversation.messages)
             if message["message_id"] == marker),
            -1,
        )
        return sum(
            1 for index, message in enumerate(conversation.messages)
            if user_id and index > marker_index
            and message["sender_user_id"] != user_id
            and not message.get("deleted") and not message.get("scheduled")
            and message["message_id"] not in hidden
        )

    def set_unread_mark(
        self, conversation_id: str, user_id: str, unread_mark: bool,
    ) -> tuple[ConversationPreferencesStatePayload, bool]:
        if type(unread_mark) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with (self._membership_lock, self._delivery_lock,
              self._state.conversation_preferences_lock, self._state.persistence_guard()):
            self._require_participant(conversation_id, user_id)
            if not self.conversation_visible(user_id, conversation_id):
                raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
            previous = self._state.conversation_unread_marks.get(user_id)
            changed = (conversation_id in (previous or ())) != unread_mark
            if changed:
                previous_version = self._state.conversation_preference_versions.get((user_id, conversation_id))
                remaining = set(previous or ())
                if unread_mark:
                    remaining.add(conversation_id)
                else:
                    remaining.discard(conversation_id)
                if remaining:
                    self._state.conversation_unread_marks[user_id] = remaining
                else:
                    self._state.conversation_unread_marks.pop(user_id, None)
                try:
                    advance_preference_version(self._state, user_id, conversation_id)
                    self._state.save_runtime_state()
                except Exception:  # noqa: BLE001 - restore every staged domain before a durable error
                    if previous is None:
                        self._state.conversation_unread_marks.pop(user_id, None)
                    else:
                        self._state.conversation_unread_marks[user_id] = previous
                    restore_preference_version(self._state, user_id, conversation_id, previous_version)
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not save the unread reminder. Try again.") from None
            preferences = preference_snapshot(self._state, user_id, conversation_id)
            assert preferences is not None
            return preferences, changed

    def message_media_unread(self, conversation_id: str, message_id: str, viewer: str) -> bool | None:
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, viewer)
            message = self._find_visible_message(conversation, message_id, viewer)
            return media_unread(conversation, message, viewer)

    def message_mentions_snapshot(
        self, conversation_id: str, viewer: str, message_ids: Iterable[str] = (),
    ) -> dict:
        with self._membership_lock, self._delivery_lock, self._state.persistence_guard():
            conversation = self._require_participant(conversation_id, viewer)
            visible = self._visible_history(conversation, viewer)
            selected = set(message_ids)
            return {
                "conversation_id": conversation_id,
                "mention_state": conversation_mentions(conversation, viewer, visible),
                "messages": [
                    {"message_id": row["message_id"], "mention_status": status}
                    for row in visible if row["message_id"] in selected
                    if (status := mention_status(conversation, row, viewer)) is not None
                ],
            }

    def mark_message_mentions_read(
        self, *, conversation_id: str, reader_user_id: str, message_ids: list[str], now_ms: int,
    ) -> tuple[dict, bool]:
        if (not isinstance(message_ids, list) or not 1 <= len(message_ids) <= 100
                or any(not isinstance(mid, str) or not mid for mid in message_ids)
                or len(set(message_ids)) != len(message_ids)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self.message_mutation():
            conversation = self._require_participant(conversation_id, reader_user_id)
            if conversation.effective_peer_kind != "group":
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            selected = [self._find_visible_message(conversation, mid, reader_user_id)
                        for mid in message_ids]
            pending = []
            for row in selected:
                if (row.get("deleted") or row.get("scheduled")
                        or (row.get("expires_at_ms") and row["expires_at_ms"] <= now_ms)):
                    raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
                status = mention_status(conversation, row, reader_user_id)
                if status is None:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                       "Mention receipts are unavailable for this historical message.")
                if status and status["unread"]:
                    if media_unread(conversation, row, reader_user_id) is True:
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                           "Play the media before marking this mention as read.")
                    pending.append(row)
            sequence, changes = conversation.change_seq, list(conversation.changes)
            previous = [(row, row.get(MENTION_READ_USERS)) for row in pending]
            try:
                for row in pending:
                    row[MENTION_READ_USERS] = [*row.get(MENTION_READ_USERS, []), reader_user_id]
                    self._record_change(
                        conversation, kind="mention_read", message_id=row["message_id"],
                        mention_owner_user_id=reader_user_id,
                    )
                if pending:
                    self._state.save_runtime_state()
            except Exception:
                for row, readers in previous:
                    if readers is None:
                        row.pop(MENTION_READ_USERS, None)
                    else:
                        row[MENTION_READ_USERS] = readers
                conversation.change_seq, conversation.changes = sequence, changes
                raise ServiceError(ErrorCode.UNKNOWN, "The mention receipt could not be saved.") from None
            return self.message_mentions_snapshot(conversation_id, reader_user_id, message_ids), bool(pending)

    def mark_message_media_read(
        self, *, conversation_id: str, message_id: str, attachment_id: str,
        reader_user_id: str, now_ms: int,
    ) -> tuple[MessageMediaReadUpdatePayload, list[str]]:
        with self.message_mutation():
            conversation = self._require_participant(conversation_id, reader_user_id)
            message = self._find_visible_message(conversation, message_id, reader_user_id)
            if (message.get("deleted")
                    or (message.get("expires_at_ms") and message["expires_at_ms"] <= now_ms)):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            if (message.get("attachment_id") != attachment_id
                    or message.get("sender_user_id") == reader_user_id
                    or media_unread(conversation, message, reader_user_id) is None):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "This media cannot be marked as played.")
            readers = message[MEDIA_READ_USERS]
            if reader_user_id not in readers:
                sequence, changes = conversation.change_seq, list(conversation.changes)
                message[MEDIA_READ_USERS] = [*readers, reader_user_id]
                try:
                    self._record_change(conversation, kind="media_read", message_id=message_id,
                                        reader_user_id=reader_user_id)
                    self._state.save_runtime_state()
                except Exception:  # noqa: BLE001 - restore before reporting a durable failure
                    message[MEDIA_READ_USERS] = readers
                    conversation.change_seq, conversation.changes = sequence, changes
                    raise ServiceError(ErrorCode.UNKNOWN, "The media receipt could not be saved.") from None
            return (MessageMediaReadUpdatePayload(conversation_id, message_id, attachment_id),
                    media_read_recipients(conversation, message, reader_user_id))

    def mark_read(
        self,
        *,
        conversation_id: str,
        reader_user_id: str,
        message_id: str,
        now_ms: int | None = None,
    ) -> MessageReadUpdatePayload:
        with (self._membership_lock, self._delivery_lock,
              self._state.conversation_preferences_lock, self._state.persistence_guard()):
            conversation = self._require_participant(conversation_id, reader_user_id)
            history = self._visible_history(conversation, reader_user_id)
            index_by_id = {message["message_id"]: i for i, message in enumerate(history)}
            if message_id not in index_by_id:
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            current = conversation.read_markers.get(reader_user_id)
            current_idx = index_by_id.get(current, -1)
            new_idx = index_by_id[message_id]
            effective_id = message_id if current is None or new_idx > current_idx else current
            previous_marks = self._state.conversation_unread_marks.get(reader_user_id)
            marked = conversation_id in (previous_marks or ())
            if effective_id != current or marked:
                changes, version = list(conversation.changes), conversation.change_seq
                previous_preference_version = self._state.conversation_preference_versions.get(
                    (reader_user_id, conversation_id),
                )
                stamped = []
                try:
                    if effective_id != current:
                        if conversation.effective_peer_kind == "user" and len(conversation.participant_user_ids) == 2:
                            timestamp = self._now_ms() if now_ms is None else now_ms
                            for message in history[current_idx + 1:new_idx + 1]:
                                if (message["sender_user_id"] != reader_user_id and not message.get("deleted")
                                        and not message.get("private_read_at_ms")
                                        and message.get("created_at_ms", 0) > timestamp - PRIVATE_READ_TIME_WINDOW_MS):
                                    message["private_read_at_ms"] = timestamp
                                    stamped.append(message)
                        conversation.read_markers[reader_user_id] = effective_id
                        self._record_change(conversation, kind="read_marker", reader_user_id=reader_user_id,
                                            last_read_message_id=effective_id)
                    if marked:
                        remaining = set(previous_marks)
                        remaining.discard(conversation_id)
                        if remaining:
                            self._state.conversation_unread_marks[reader_user_id] = remaining
                        else:
                            self._state.conversation_unread_marks.pop(reader_user_id, None)
                        advance_preference_version(self._state, reader_user_id, conversation_id)
                    self._state.save_runtime_state()
                except Exception:  # noqa: BLE001 - restore every staged domain before a durable error
                    conversation.changes, conversation.change_seq = changes, version
                    if current is None:
                        conversation.read_markers.pop(reader_user_id, None)
                    else:
                        conversation.read_markers[reader_user_id] = current
                    for message in stamped:
                        message.pop("private_read_at_ms", None)
                    if previous_marks is None:
                        self._state.conversation_unread_marks.pop(reader_user_id, None)
                    else:
                        self._state.conversation_unread_marks[reader_user_id] = previous_marks
                    restore_preference_version(
                        self._state, reader_user_id, conversation_id, previous_preference_version,
                    )
                    raise ServiceError(ErrorCode.UNKNOWN, "The read receipt could not be saved.") from None
        return MessageReadUpdatePayload(
            conversation_id=conversation_id,
            reader_user_id=reader_user_id,
            last_read_message_id=effective_id,
        )

    def private_read_time(self, conversation_id: str, actor: str, message_id: str, now_ms: int) -> tuple[str, int]:
        with self._membership_lock, self._delivery_lock:
            conversation = self._require_participant(conversation_id, actor)
            message = self._find_visible_message(conversation, message_id, actor)
            if (conversation.effective_peer_kind != "user" or len(conversation.participant_user_ids) != 2
                    or message["sender_user_id"] != actor or message.get("deleted")
                    or message.get("created_at_ms", 0) <= now_ms - PRIVATE_READ_TIME_WINDOW_MS):
                return "", 0
            reader = next(user for user in conversation.participant_user_ids if user != actor)
            return reader, int(message.get("private_read_at_ms", 0))

    def require_message_delivery(self, conversation_id: str, user_id: str) -> ConversationRecord:
        conversation = self.require_post_management(conversation_id, user_id)
        self._require_private_delivery(conversation, user_id)
        return conversation

    def _require_private_delivery(self, conversation: ConversationRecord, user_id: str) -> None:
        if conversation.effective_peer_kind == "channel" or len(conversation.participant_user_ids) != 2:
            return
        recipient = next((peer for peer in conversation.participant_user_ids if peer != user_id), "")
        if conversation.effective_peer_kind == "user" and recipient == TOMBSTONE_USER_ID:
            raise ServiceError(ErrorCode.UNKNOWN_USER, "This account was deleted.")
        if any(entry.target_user_id == user_id for entry in self._state.blocked_users.get(recipient, ())):
            raise ServiceError(ErrorCode.BLOCKED_BY_RECIPIENT)

    def require_post_management(self, conversation_id: str, user_id: str) -> ConversationRecord:
        conversation = self._require_participant(conversation_id, user_id)
        if (conversation.effective_peer_kind == "channel"
                and self._role_of(conversation, user_id) not in ("owner", "admin")):
            raise ServiceError(ErrorCode.CHANNEL_POST_FORBIDDEN)
        return conversation

    def _require_participant(
        self, conversation_id: str, user_id: str
    ) -> ConversationRecord:
        conversation = self._state.conversations.get(conversation_id)
        if conversation is None:
            raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
        if user_id not in conversation.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        return conversation

    def _descriptor(
        self,
        conversation: ConversationRecord,
        *,
        viewer_user_id: str = "",
        messages: list[dict] | None = None,
        changes: list[dict[str, object]] | None = None,
        include_scheduled: bool = False,
        next_before_message_id: str = "",
        has_more: bool = False,
    ) -> ConversationDescriptor:
        with self._state.persistence_guard():
            return self._descriptor_locked(
                conversation,
                viewer_user_id=viewer_user_id,
                messages=messages,
                changes=changes,
                include_scheduled=include_scheduled,
                next_before_message_id=next_before_message_id,
                has_more=has_more,
            )

    def _descriptor_locked(
        self,
        conversation: ConversationRecord,
        *,
        viewer_user_id: str = "",
        messages: list[dict] | None = None,
        changes: list[dict[str, object]] | None = None,
        include_scheduled: bool = False,
        next_before_message_id: str = "",
        has_more: bool = False,
    ) -> ConversationDescriptor:
        source_messages = conversation.messages if messages is None else messages
        changed_media = {
            message["message_id"]: message for message in conversation.messages
        } if changes and any(change.get("kind") == "media_read" for change in changes) else {}
        changed_polls = {}
        if changes and any(change.get("kind") == "poll_updated" for change in changes):
            changed_polls = {
                message["message_id"]: message
                for message in conversation.messages
                if "poll" in message
            }
        changed_checklists = {}
        if changes and any(change.get("kind") == "checklist_updated" for change in changes):
            changed_checklists = {
                message["message_id"]: message
                for message in conversation.messages
                if "checklist" in message
            }
        hidden = self.hidden_message_ids(conversation.conversation_id, viewer_user_id)
        visible_messages = [
            message
            for message in source_messages
            if (include_scheduled or not message.get("scheduled"))
            and message["message_id"] not in hidden
        ]
        title = self._viewer_title(conversation, viewer_user_id)
        unread_count = self._unread_count(conversation, viewer_user_id)
        mention_rows = {row["message_id"]: row for row in conversation.messages}
        return ConversationDescriptor(
            conversation_id=conversation.conversation_id,
            participant_user_ids=list(conversation.participant_user_ids),
            user_display_names=self.conversation_user_display_names(conversation.conversation_id, viewer_user_id),
            messages=[
                MessageDescriptor(
                    message_id=message["message_id"],
                    grouped_id=optional_media_group_id(message.get("grouped_id", "")),
                    sender_user_id=message["sender_user_id"],
                    business_bot=stored_bot_author(message.get("business_bot")),
                    text=message["text"],
                    created_at_ms=int(message.get("created_at_ms", 0)),
                    edited=bool(message.get("edited", False)),
                    deleted=bool(message.get("deleted", False)),
                    attachment_id=str(message.get("attachment_id", "")),
                    filename=self._attachment_meta(message)[0],
                    mime_type=self._attachment_meta(message)[1],
                    size_bytes=self._attachment_meta(message)[2],
                    reply_to_message_id=str(message.get("reply_to_message_id", "")),
                    forwarded_from_conversation_id=str(
                        message.get("forwarded_from_conversation_id", "")
                    ),
                    forwarded_from_message_id=str(message.get("forwarded_from_message_id", "")),
                    forwarded_from_sender_user_id=str(
                        message.get("forwarded_from_sender_user_id", "")
                    ),
                    forwarded_from_name=str(message.get("forwarded_from_name", "")),
                    reaction_summary=self._reaction_summary(message),
                    pinned=pinned_for_viewer(conversation, message, viewer_user_id),
                    poll=self._poll_descriptor(message, viewer_user_id, conversation.conversation_id),
                    checklist=self._checklist_descriptor(message),
                    contact_card=self._contact_card(message),
                    formatting=message.get("formatting") if not message.get("deleted") else None,
                    document_media=message.get("document_media")
                    if not message.get("deleted")
                    else None,
                    pin_action=pin_action_payload(message.get("pin_action")) if not message.get("deleted") else None,
                    call_action=call_message_payload(message.get("call_action"))
                    if not message.get("deleted")
                    else None,
                    story_reply_to_id=str(message.get("story_reply_to_id", ""))
                    if not message.get("deleted")
                    else "",
                    silent=bool(message.get("silent", False)),
                    scheduled_at_ms=int(message.get("scheduled_at_ms", 0) or 0),
                    schedule_repeat_period=int(message.get("schedule_repeat_period", 0))
                    if message.get("scheduled")
                    else 0,
                    scheduled=bool(message.get("scheduled", False)),
                    media_unread=media_unread(conversation, message, viewer_user_id),
                    mention_status=mention_status(conversation, message, viewer_user_id),
                )
                for message in visible_messages
            ],
            title=title,
            unread_count=unread_count if viewer_user_id else None,
            read_markers={
                user: mid for user, mid in conversation.read_markers.items() if mid not in hidden
            },
            version=conversation.change_seq,
            mention_state=conversation_mentions(
                conversation, viewer_user_id, self._visible_history(conversation, viewer_user_id),
            ) if viewer_user_id else None,
            changes=[
                ConversationChangeDescriptor(
                    version=int(change.get("version", 0)),
                    kind=str(change.get("kind", "")),
                    mention_status=mention_status(
                        conversation, mention_rows.get(change.get("message_id"), {}), viewer_user_id,
                    ),
                    message_id=str(change.get("message_id", "")),
                    grouped_id=optional_media_group_id(
                        mention_rows.get(change.get("message_id"), {}).get("grouped_id", ""),
                    ),
                    sender_user_id=str(change.get("sender_user_id", "")),
                    business_bot=stored_bot_author(
                        mention_rows.get(change.get("message_id"), {}).get("business_bot")),
                    text=str(change.get("text", "")),
                    reader_user_id="" if change.get("kind") == "media_read"
                    else str(change.get("reader_user_id", "")),
                    last_read_message_id=str(change.get("last_read_message_id", "")),
                    reply_to_message_id=str(change.get("reply_to_message_id", "")),
                    forwarded_from_conversation_id=str(
                        change.get("forwarded_from_conversation_id", "")
                    ),
                    forwarded_from_message_id=str(change.get("forwarded_from_message_id", "")),
                    forwarded_from_sender_user_id=str(
                        change.get("forwarded_from_sender_user_id", "")
                    ),
                    forwarded_from_name=str(change.get("forwarded_from_name", "")),
                    reaction_summary=str(change.get("reaction_summary", "")),
                    pinned=bool(change.get("pinned", False)),
                    silent=bool(change.get("silent", False)),
                    scheduled_at_ms=int(change.get("scheduled_at_ms", 0) or 0),
                    schedule_repeat_period=int(change.get("schedule_repeat_period", 0))
                    if change.get("scheduled")
                    else 0,
                    scheduled=bool(change.get("scheduled", False)),
                    attachment_id=str(changed_media.get(change.get("message_id"), {}).get("attachment_id", ""))
                    if change.get("kind") == "media_read" else "",
                    media_unread=media_unread(
                        conversation, changed_media.get(change.get("message_id"), {}), viewer_user_id,
                    ) if change.get("kind") == "media_read" else None,
                    formatting=change.get("formatting"),
                    pin_action=pin_action_payload(change.get("pin_action")),
                    poll=self._poll_descriptor(
                        changed_polls.get(change.get("message_id"), {}), viewer_user_id, conversation.conversation_id
                    )
                    if change.get("kind") == "poll_updated"
                    else None,
                    checklist=self._checklist_descriptor(
                        changed_checklists.get(change.get("message_id"), {})
                    )
                    if change.get("kind") == "checklist_updated"
                    else None,
                )
                for change in ([] if changes is None else changes)
                if private_pin_change_visible(change, viewer_user_id)
                and (not change.get("mention_owner_user_id")
                     or change["mention_owner_user_id"] == viewer_user_id)
                and change.get("message_id") not in hidden
                and change.get("last_read_message_id") not in hidden
                and (change.get("kind") != "media_read" or viewer_user_id in media_read_recipients(
                    conversation, changed_media.get(change.get("message_id"), {}),
                    str(change.get("reader_user_id", "")),
                ))
            ],
            next_before_message_id=next_before_message_id,
            has_more=has_more,
            avatar_attachment_id=conversation.avatar_attachment_id,
            roles=dict(conversation.roles),
            peer_kind=conversation.effective_peer_kind,
            channel_username=conversation.channel_username,
            channel_description=conversation.channel_description,
            auto_delete_seconds=conversation.auto_delete_seconds,
            group_policy=self._group_policy(conversation)
            if conversation.effective_peer_kind == "group"
            else None,
            group_member_tags=self._visible_group_tags(conversation)
            if conversation.effective_peer_kind == "group"
            else {},
            group_member_tag_revision=conversation.group_policy.get("tag_revision", 0),
            full_snapshot=messages is None,
        )

    def _message_history_page(
        self,
        conversation: ConversationRecord,
        *,
        limit: int,
        before_message_id: str = "",
        viewer_user_id: str = "",
    ) -> tuple[list[dict], str, bool]:
        limit = max(1, min(limit, 100))
        visible_messages = self._visible_history(conversation, viewer_user_id)
        end = len(visible_messages)
        if before_message_id:
            for index, message in enumerate(visible_messages):
                if message.get("message_id") == before_message_id:
                    end = index
                    break
            else:
                end = 0
        start = max(0, end - limit)
        page = visible_messages[start:end]
        has_more = start > 0
        next_before_message_id = str(page[0].get("message_id", "")) if has_more and page else ""
        return page, next_before_message_id, has_more

    def _attachment_meta(self, message: dict) -> tuple[str, str, int]:
        attachment_id = str(message.get("attachment_id", ""))
        attachment = self._state.attachments.get(attachment_id)
        if attachment is None:
            return "", "", 0
        return attachment.filename, attachment.mime_type, attachment.size_bytes

    def _shared_media_matches(
        self,
        kind: str,
        *,
        text: str,
        attachment_id: str,
        mime_type: str,
        link: str,
        document_media: dict | None = None,
    ) -> bool:
        if kind in ("link", "links"):
            return bool(link)
        document_kind = document_media.get("kind", "") if isinstance(document_media, dict) else ""
        if document_kind == "sticker":
            return False
        if document_kind == "voice":
            return bool(attachment_id) and kind in ("voice", "audio")
        if document_kind == "music":
            return bool(attachment_id) and kind in ("music", "audio")
        if document_kind == "video_note":
            return bool(attachment_id) and kind in ("voice", "video_note", "video_notes", "round")
        sent_as_file = document_kind == "file"
        animation = not sent_as_file and (document_kind == "animation" or mime_type == "image/gif")
        if kind in ("gif", "gifs", "animation", "animations"):
            return bool(attachment_id) and animation
        if animation:
            return False
        if sent_as_file:
            return bool(attachment_id) and kind in ("file", "files", "documents")
        if kind in ("voice", "audio"):
            return bool(attachment_id) and mime_type.startswith("audio/")
        if kind in ("file", "files", "documents"):
            return bool(attachment_id) and not (
                mime_type.startswith("image/")
                or mime_type.startswith("video/")
                or mime_type.startswith("audio/")
            )
        return bool(attachment_id) and (
            mime_type.startswith("image/") or mime_type.startswith("video/")
        )

    def _first_link(self, text: str) -> str:
        for token in text.split():
            stripped = token.strip("()[]{}<>.,;!?'\"")
            if stripped.startswith(("http://", "https://", "t.me/")):
                return stripped
        return ""

    def _reaction_summary(self, message: dict) -> str:
        reactions = message.get("reactions", {})
        if not isinstance(reactions, dict):
            return ""
        parts: list[str] = []
        for emoji in sorted(str(key) for key in reactions):
            users = reactions.get(emoji, [])
            if not isinstance(users, list) or not users:
                continue
            parts.append(f"{emoji}:{len(users)}")
        return ",".join(parts)

    def can_close_poll(self, conversation: ConversationRecord, message: dict, viewer: str) -> bool:
        if (not isinstance(message.get("poll"), dict) or message.get("deleted")
                or message.get("scheduled") or message.get("poll_forwarded")
                or any(message.get(name) for name in (
                    "send_request_id", "forwarded_from_name", "forwarded_from_sender_user_id",
                    "forwarded_from_conversation_id", "forwarded_from_message_id",
                    "saved_source_conversation_id", "saved_source_message_id"))):
            return False
        try:
            if self.require_post_management(conversation.conversation_id, viewer) is not conversation:
                return False
        except ServiceError:
            return False
        record = poll_record_for_message(message, self._state.poll_records)
        creator = record.creator_user_id if record is not None else message["sender_user_id"]
        return (viewer == creator or (conversation.effective_peer_kind == "channel"
                                     and self._role_of(conversation, viewer) in ("owner", "admin")))

    def _poll_descriptor(self, message: dict, viewer: str, conversation_id: str):
        record = poll_record_for_message(message, self._state.poll_records)
        if not isinstance(message.get("poll"), dict):
            return None
        creator = record.creator_user_id if record is not None else message["sender_user_id"]
        descriptor = PollsService.wire_descriptor(message, viewer, creator_user_id=creator)
        if descriptor is not None:
            conversation = self._state.conversations.get(conversation_id)
            descriptor.can_close = bool(conversation is not None and not descriptor.closed
                                        and self.can_close_poll(conversation, message, viewer))
            descriptor.can_add_option = bool(
                conversation is not None and viewer in conversation.participant_user_ids
                and PollsService.original_context(message) and descriptor.open_answers
                and descriptor.public_votes and not descriptor.quiz and not descriptor.closed
                and len(descriptor.options) < 12)
        return descriptor

    def _messages_after(
        self, conversation: ConversationRecord, cursor_message_id: str, viewer_user_id: str = ""
    ) -> list[dict] | None:
        visible_messages = self._visible_history(conversation, viewer_user_id)
        for index, message in enumerate(visible_messages):
            if message.get("message_id") == cursor_message_id:
                return visible_messages[index + 1 :]
        return None

    def _changes_after(
        self, conversation: ConversationRecord, version: int
    ) -> list[dict[str, object]] | None:
        if not conversation.changes and version < conversation.change_seq:
            return None
        if conversation.changes:
            oldest_version = int(conversation.changes[0].get("version", 0))
            if version < oldest_version - 1:
                return None
        return [
            change for change in conversation.changes
            if int(change.get("version", 0)) > version
        ]

    def _record_change(
        self,
        conversation: ConversationRecord,
        *,
        kind: str,
        message_id: str = "",
        sender_user_id: str = "",
        text: str = "",
        reader_user_id: str = "",
        last_read_message_id: str = "",
        reply_to_message_id: str = "",
        forwarded_from_conversation_id: str = "",
        forwarded_from_message_id: str = "",
        forwarded_from_sender_user_id: str = "",
        reaction_summary: str = "",
        pinned: bool = False,
        pin_owner_user_id: str = "",
        mention_owner_user_id: str = "",
        silent: bool = False,
        scheduled_at_ms: int = 0,
        scheduled: bool = False,
        formatting: dict | None = None,
        pin_action: PinMessageActionPayload | None = None,
    ) -> None:
        conversation.change_seq += 1
        conversation.changes.append(
            {
                "version": conversation.change_seq,
                "kind": kind,
                "message_id": message_id,
                "sender_user_id": sender_user_id,
                "text": text,
                "reader_user_id": reader_user_id,
                "last_read_message_id": last_read_message_id,
                "reply_to_message_id": reply_to_message_id,
                "forwarded_from_conversation_id": forwarded_from_conversation_id,
                "forwarded_from_message_id": forwarded_from_message_id,
                "forwarded_from_sender_user_id": forwarded_from_sender_user_id,
                "reaction_summary": reaction_summary,
                "pinned": pinned,
                **({PIN_OWNER_KEY: pin_owner_user_id} if pin_owner_user_id else {}),
                **({"mention_owner_user_id": mention_owner_user_id} if mention_owner_user_id else {}),
                "silent": silent,
                **({"pin_action": asdict(pin_action)} if pin_action is not None else {}),
                "scheduled_at_ms": scheduled_at_ms,
                "scheduled": scheduled,
                **({"formatting": formatting} if formatting is not None else {}),
            }
        )
        if len(conversation.changes) > MAX_CONVERSATION_CHANGES:
            conversation.changes = conversation.changes[-MAX_CONVERSATION_CHANGES:]

    def _now_ms(self) -> int:
        return int(time.time() * 1000)

    def _allocate_message_id(self, conversation: ConversationRecord) -> str:
        if conversation.effective_peer_kind == "user" and len(conversation.participant_user_ids) == 1:
            return "msg_saved_" + secrets.token_hex(16)
        with self._membership_lock, self._delivery_lock:
            message_id = f"msg_{self._message_counter}"
            self._message_counter += 1
            return message_id

    def _next_message_counter(self) -> int:
        known_ids = {message["message_id"] for record in self._state.conversations.values()
                     for message in record.messages if message.get("message_id")}
        known_ids.update(receipt.message_id for receipt in self._state.message_send_receipts.values())
        for receipt in self._state.message_send_receipts.values():
            known_ids.update(receipt.message_ids)
        for features in self._state.account_features.values():
            known_ids.update(retained_bot_message_ids(features))
        for view in self._state.history_views.values():
            known_ids.update(view.hidden_message_ids)
        highest = 1
        for message_id in known_ids:
            suffix = message_id.removeprefix("msg_")
            if message_id.startswith("msg_") and suffix.isascii() and suffix.isdecimal():
                highest = max(highest, int(suffix))
        return highest + 1
