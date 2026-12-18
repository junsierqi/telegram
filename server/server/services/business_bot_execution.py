"""Opt-in Bot sessions and scoped canonical actions without owner impersonation."""

from __future__ import annotations

from contextlib import contextmanager
from copy import deepcopy
from typing import TYPE_CHECKING, Callable, Iterator

from ..business_bot_runtime import (
    BUSINESS_BOT_RUNTIME_FEATURE, MAX_BOT_DELETION_RECEIPTS, MAX_RUNTIME_REVISION, bot_runtime,
    connection_scope, stored_bot_author, valid_deletion_request_id, valid_runtime_text,
)
from ..message_sends import intent_fingerprint, validate_send_request_id
from ..protocol import (
    BusinessBotConnectionsRequestPayload, BusinessBotEventsRequestPayload,
    BusinessBotDeleteMessagesRequestPayload, BusinessBotMarkReadRequestPayload,
    BusinessBotPhotoChunkRequestPayload,
    BusinessBotAttachmentChunkRequestPayload,
    BusinessBotReplyRequestPayload, BusinessBotSetBioRequestPayload,
    BusinessBotSetNameRequestPayload, BusinessBotSetPhotoRequestPayload,
    BusinessBotSetUsernameRequestPayload, ConversationDescriptor,
    ErrorCode, MessageDeleteBatchResponsePayload,
    MessageDeliverPayload, MessageReadUpdatePayload, ServiceError,
)
from ..state import ConversationRecord, InMemoryState
from .message_deletion_receipts import MessageDeletionReceipts
from .document_media import validate_document_media

if TYPE_CHECKING:
    from .auth import AuthService
    from .business_bots import BusinessBotsService
    from .business_bot_chats import BusinessBotChatsService
    from .chat import ChatService


_MEDIA_CONTENT_KINDS = ("photo", "file", "voice", "music", "video", "video_note", "animation", "sticker")


class BusinessBotExecutionService:
    def __init__(self, state: InMemoryState, bots: BusinessBotsService,
                 chats: BusinessBotChatsService, chat: ChatService,
                 *, auth: AuthService | None = None) -> None:
        self._state = state
        self._bots = bots
        self._chats = chats
        self._chat = chat
        self._auth = auth

    @staticmethod
    def _denied() -> ServiceError:
        return ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED,
                            "This bot message connection is not available.")

    def _principal(self, actor: str) -> dict:
        identity = self._bots.execution_identity(actor)
        if identity is None:
            raise self._denied()
        return identity

    def _connection(self, actor: str, owner: object, identifier: object) -> tuple[dict, dict]:
        self._principal(actor)
        if (not valid_runtime_text(owner, 256) or owner == actor or owner not in self._state.users
                or self._bots.registered_user(owner)
                or not valid_runtime_text(identifier, 512)):
            raise self._denied()
        settings = self._bots.get(owner)
        if (settings["configuration"]["bot_id"] != actor or not settings["execution_available"]
                or identifier != connection_scope(owner, settings["revision"])):
            raise self._denied()
        runtime = bot_runtime(self._state.account_features.get(owner, {}), actor, settings["revision"])
        if runtime is None:
            raise self._denied()
        return settings, runtime

    def set_photo(self, actor: str, request: BusinessBotSetPhotoRequestPayload,
                  *, public_photo: bool = False) -> dict:
        # Reuse canonical main-photo history; empty upload would clear all history.
        with self._chat.message_mutation():
            settings, _ = self._connection(actor, request.owner_user_id, request.connection_id)
            if not settings["execution_permissions"] & 128:
                raise self._denied()
            user = self._state.users[request.owner_user_id]
            if public_photo:
                current = self._chat.profile_photo_privacy.get(user.user_id)
                _, changed = self._chat.update_profile_photo_privacy(user.user_id, {
                    **current, "public_photo_content_b64": request.content_b64,
                })
            elif request.content_b64 == "":
                changed = bool(user.avatar_attachment_id)
                if changed:
                    self._chat.delete_profile_photo(
                        user.user_id, user.avatar_attachment_id, user.profile_photo_revision,
                    )
            else:
                self._chat.upload_avatar(user.user_id, "", request.content_b64)
                changed = True
            return {
                "bot_user_id": actor, "owner_user_id": user.user_id,
                "connection_id": request.connection_id,
                "configuration_revision": settings["revision"],
                "execution_permissions": settings["execution_permissions"], "changed": changed,
            }

    def set_username(self, actor: str, request: BusinessBotSetUsernameRequestPayload) -> dict:
        if self._auth is None:
            raise self._denied()
        if (not isinstance(request.username, str) or not request.username.isascii()
                or len(request.username) > 32):
            raise ServiceError(ErrorCode.INVALID_PROFILE_USERNAME)
        result: dict = {}

        @contextmanager
        def related_update() -> Iterator[None]:
            # Match owner credential ordering before checking delegated authority.
            with self._chat.message_mutation():
                settings, _ = self._connection(actor, request.owner_user_id, request.connection_id)
                if not settings["execution_permissions"] & 256:
                    raise self._denied()
                user = self._state.users[request.owner_user_id]
                previous = user.public_username
                yield
                result.update({
                    "bot_user_id": actor, "owner_user_id": user.user_id,
                    "connection_id": request.connection_id,
                    "configuration_revision": settings["revision"],
                    "execution_permissions": settings["execution_permissions"],
                    "changed": previous != user.public_username,
                })

        self._auth.update_profile_username(
            request.owner_user_id, request.username, related_update=related_update(),
        )
        return result

    def set_bio(self, actor: str, request: BusinessBotSetBioRequestPayload) -> dict:
        if self._auth is None:
            raise self._denied()
        if (not isinstance(request.bio, str)
                or any(0xD800 <= ord(char) <= 0xDFFF for char in request.bio)):
            raise ServiceError(ErrorCode.INVALID_PROFILE_BIO)
        result: dict = {}

        @contextmanager
        def related_update() -> Iterator[None]:
            # Credential-first ordering matches ordinary owner profile writes.
            with self._chat.message_mutation():
                settings, _ = self._connection(actor, request.owner_user_id, request.connection_id)
                if not settings["execution_permissions"] & 64:
                    raise self._denied()
                user = self._state.users[request.owner_user_id]
                previous = user.bio
                yield
                result.update({
                    "bot_user_id": actor, "owner_user_id": user.user_id,
                    "connection_id": request.connection_id,
                    "configuration_revision": settings["revision"],
                    "execution_permissions": settings["execution_permissions"],
                    "bio": user.bio, "bio_limit": self._auth.profile_bio_limit(user.user_id),
                    "changed": previous != user.bio,
                })

        self._auth.update_profile_bio(
            request.owner_user_id, request.bio, related_update=related_update(),
        )
        return result

    def set_name(self, actor: str, request: BusinessBotSetNameRequestPayload
                 ) -> tuple[dict, list[ConversationDescriptor]]:
        if self._auth is None:
            raise self._denied()
        updates: list[ConversationDescriptor] = []
        result: dict = {}

        @contextmanager
        def related_update() -> Iterator[Callable[[], None]]:
            # Auth enters this after its credential lock, matching self-name edits.
            # Global profile consent does not depend on a particular chat's pause.
            with self._chat.message_mutation():
                settings, _ = self._connection(actor, request.owner_user_id, request.connection_id)
                if not settings["execution_permissions"] & 32:
                    raise self._denied()
                user = self._state.users[request.owner_user_id]
                previous = (user.display_name, user.first_name, user.last_name)
                with self._chat.user_name_update(request.owner_user_id, updates) as mark_related:
                    yield mark_related
                result.update({
                    "bot_user_id": actor, "owner_user_id": user.user_id,
                    "connection_id": request.connection_id,
                    "configuration_revision": settings["revision"],
                    "execution_permissions": settings["execution_permissions"],
                    "first_name": user.first_name, "last_name": user.last_name,
                    "display_name": user.public_display_name,
                    "changed": previous != (user.display_name, user.first_name, user.last_name),
                })

        self._auth.update_name_parts(
            request.owner_user_id, request.first_name, request.last_name,
            related_update=related_update(),
        )
        return result, updates

    def _connection_value(self, owner: str, settings: dict) -> dict:
        pauses = self._chats.pause_revision(owner, settings["configuration"]["bot_id"])
        return {
            "owner_user_id": owner, "owner_name": self._state.users[owner].public_display_name,
            "connection_id": connection_scope(owner, settings["revision"]),
            "configuration_revision": settings["revision"], "pause_revision": pauses,
            "execution_permissions": settings["execution_permissions"],
        }

    def connections(self, actor: str, request: BusinessBotConnectionsRequestPayload) -> dict:
        with self._chat.message_mutation():
            self._principal(actor)
            if (not valid_runtime_text(request.after_owner_user_id, 256, empty=True)
                    or type(request.limit) is not int or not 1 <= request.limit <= 30):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            owners = []
            for owner in sorted(self._state.account_features):
                if owner <= request.after_owner_user_id or owner not in self._state.users:
                    continue
                configuration = self._state.account_features[owner].get("business_bots", {}).get("configuration", {})
                if configuration.get("bot_id") != actor or self._bots.registered_user(owner):
                    continue
                settings = self._bots.get(owner)
                if settings["execution_available"]:
                    owners.append(self._connection_value(owner, settings))
                if len(owners) > request.limit:
                    break
            page = owners[:request.limit]
            return {"bot_user_id": actor, "connections": page, "has_more": len(owners) > request.limit,
                    "next_owner_user_id": page[-1]["owner_user_id"] if len(owners) > request.limit else ""}

    @staticmethod
    def _message_value(message: dict) -> dict:
        return {"message_id": message["message_id"], "sender_user_id": message["sender_user_id"],
                "text": message["text"], "created_at_ms": int(message.get("created_at_ms", 0)),
                "reply_to_message_id": message.get("reply_to_message_id", ""),
                "business_bot": stored_bot_author(message.get("business_bot"))}

    def _attachment_value(self, message: dict, *, documents: bool) -> dict:
        attachment = self._state.attachments[message["attachment_id"]]
        value = {
            "attachment_id": attachment.attachment_id, "filename": attachment.filename,
            "mime_type": attachment.mime_type.split(";", 1)[0].strip().lower(),
            "size_bytes": attachment.size_bytes,
        }
        if documents:
            document = message.get("document_media")
            value["document_media"] = (
                validate_document_media(document, value["mime_type"]) if document is not None else None)
        return value

    def events(self, actor: str, request: BusinessBotEventsRequestPayload, *, photos: bool = False) -> dict:
        return self._events(actor, request, kind="photo" if photos else "text")

    def file_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="file")

    def voice_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="voice")

    def music_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="music")

    def video_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="video")

    def video_note_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="video_note")

    def animation_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="animation")

    def sticker_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="sticker")

    def edit_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._events(actor, request, kind="edit")

    def deletion_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._deletion_events(actor, request, media=False)

    def media_deletion_events(self, actor: str, request: BusinessBotEventsRequestPayload) -> dict:
        return self._deletion_events(actor, request, media=True)

    def _deletion_events(self, actor: str, request: BusinessBotEventsRequestPayload, *, media: bool) -> dict:
        prefix = "media_" if media else ""
        with self._chat.message_mutation():
            settings, runtime = self._connection(actor, request.owner_user_id, request.connection_id)
            if not runtime[prefix + "deletion_event_access"]:
                raise self._denied()
            ceiling = runtime["next_" + prefix + "deletion_event_id"]
            if (type(request.after_event_id) is not int or not 0 <= request.after_event_id <= ceiling
                    or type(request.limit) is not int or not 1 <= request.limit <= 30):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            events = []
            cursor = request.after_event_id
            for event in runtime[prefix + "deletion_events"]:
                if event["event_id"] <= cursor:
                    continue
                cursor = event["event_id"]
                try:
                    policy = self._chats.get(request.owner_user_id, event["conversation_id"])
                    if not policy["execution_permissions"] & 1 or not self._chat.business_message_removed(
                            event["conversation_id"], request.owner_user_id, event["message_id"]):
                        continue
                except ServiceError:
                    continue
                events.append({**event, "peer_user_id": policy["peer_user_id"]})
                if len(events) == request.limit:
                    break
            if len(events) < request.limit:
                cursor = ceiling
            return {"bot_user_id": actor, **self._connection_value(request.owner_user_id, settings),
                    "events": events, "next_event_id": cursor, "has_more": cursor < ceiling}

    def _events(self, actor: str, request: BusinessBotEventsRequestPayload, *, kind: str) -> dict:
        with self._chat.message_mutation():
            settings, runtime = self._connection(actor, request.owner_user_id, request.connection_id)
            if kind != "text" and not runtime[kind + "_access"]:
                raise self._denied()
            last_event = runtime["next_edit_event_id"] if kind == "edit" else runtime["next_event_id"]
            references = runtime["edit_events"] if kind == "edit" else runtime["events"]
            if (type(request.after_event_id) is not int
                    or not 0 <= request.after_event_id <= last_event
                    or type(request.limit) is not int or not 1 <= request.limit <= 30):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            events = []
            cursor = request.after_event_id
            for event in references:
                if event["event_id"] <= cursor:
                    continue
                cursor = event["event_id"]
                try:
                    policy = self._chats.get(request.owner_user_id, event["conversation_id"])
                    if not policy["execution_permissions"] & 1:
                        continue
                    message = self._read_observed_message(
                        kind, event["conversation_id"], request.owner_user_id, event["message_id"])
                except ServiceError:
                    continue
                if message is None:
                    continue
                value = self._message_value(message)
                if kind not in ("text", "edit"):
                    value[kind] = self._attachment_value(message, documents=kind != "photo")
                events.append({"event_id": event["event_id"], "conversation_id": event["conversation_id"],
                    "peer_user_id": policy["peer_user_id"], "message": value})
                if len(events) == request.limit:
                    break
            if kind == "edit" and len(events) < request.limit:
                cursor = last_event
            return {"bot_user_id": actor, **self._connection_value(request.owner_user_id, settings),
                    "events": events, "next_event_id": cursor, "has_more": cursor < last_event}

    def _read_observed_message(self, kind: str, conversation_id: str, owner: str, message_id: str) -> dict | None:
        read_message = {
            "text": self._chat.business_text_message,
            "edit": self._chat.business_edited_text_message,
            "photo": self._chat.business_photo_message,
            "file": self._chat.business_file_message,
            "voice": self._chat.business_voice_message,
            "music": self._chat.business_music_message,
            "video": self._chat.business_video_message,
            "video_note": self._chat.business_video_note_message,
            "animation": self._chat.business_animation_message,
            "sticker": self._chat.business_sticker_message,
        }[kind]
        return read_message(conversation_id, owner, message_id)

    def _media_removal_observable(self, runtime: dict, conversation_id: str, owner: str, message: dict) -> bool:
        if self._chat.is_business_text(message):
            return False
        return any(runtime[kind + "_access"] and self._read_observed_message(
            kind, conversation_id, owner, message["message_id"]) is not None for kind in _MEDIA_CONTENT_KINDS)

    def photo_chunk(self, actor: str, request: BusinessBotPhotoChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="photo")

    def file_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="file")

    def voice_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="voice")

    def music_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="music")

    def video_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="video")

    def video_note_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="video_note")

    def animation_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="animation")

    def sticker_chunk(self, actor: str, request: BusinessBotAttachmentChunkRequestPayload) -> dict:
        return self._attachment_chunk(actor, request, kind="sticker")

    def _attachment_chunk(self, actor: str,
                          request: BusinessBotPhotoChunkRequestPayload | BusinessBotAttachmentChunkRequestPayload,
                          *, kind: str) -> dict:
        with self._chat.message_mutation():
            settings, runtime = self._connection(actor, request.owner_user_id, request.connection_id)
            if not runtime[kind + "_access"]:
                raise self._denied()
            if (not valid_runtime_text(request.conversation_id, 128)
                    or not valid_runtime_text(request.message_id, 256)
                    or not valid_runtime_text(request.attachment_id, 256)
                    or type(request.pause_revision) is not int
                    or not 0 <= request.pause_revision <= MAX_RUNTIME_REVISION
                    or type(request.offset_bytes) is not int
                    or not 0 <= request.offset_bytes <= MAX_RUNTIME_REVISION
                    or type(request.limit_bytes) is not int or request.limit_bytes <= 0):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            policy = self._chats.get(request.owner_user_id, request.conversation_id)
            if request.pause_revision != policy["pause_revision"]:
                raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT,
                                   "Bot chat controls changed on another device.")
            if not policy["execution_permissions"] & 1 or not any(
                event["conversation_id"] == request.conversation_id
                and event["message_id"] == request.message_id for event in runtime["events"]
            ):
                raise self._denied()
            read_message = {
                "photo": self._chat.business_photo_message,
                "file": self._chat.business_file_message,
                "voice": self._chat.business_voice_message,
                "music": self._chat.business_music_message,
                "video": self._chat.business_video_message,
                "video_note": self._chat.business_video_note_message,
                "animation": self._chat.business_animation_message,
                "sticker": self._chat.business_sticker_message,
            }[kind]
            message = read_message(
                request.conversation_id, request.owner_user_id, request.message_id)
            if message is None or message["attachment_id"] != request.attachment_id:
                raise self._denied()
            chunk = self._chat.fetch_attachment_chunk(
                attachment_id=request.attachment_id, requester_user_id=request.owner_user_id,
                offset_bytes=request.offset_bytes, limit_bytes=request.limit_bytes,
            )
            # The current visible reference grants bytes, not the original
            # upload's conversation or uploader metadata (which may be private).
            attachment = {**self._attachment_value(message, documents=kind != "photo"), "offset_bytes": chunk.offset_bytes,
                          "complete": chunk.complete, "content_b64": chunk.content_b64}
            return {"bot_user_id": actor, **self._connection_value(request.owner_user_id, settings),
                    "conversation_id": request.conversation_id, "peer_user_id": policy["peer_user_id"],
                    "message_id": request.message_id, kind: attachment}

    @contextmanager
    def stage_messages(self, conversation: ConversationRecord, messages: list[dict]) -> Iterator[None]:
        """Called only inside the canonical message transaction; never saves separately."""
        previous = {}
        if self._bots.execution_enabled and conversation.effective_peer_kind == "user":
            for owner in conversation.participant_user_ids:
                try:
                    policy = self._chats.get(owner, conversation.conversation_id)
                    if not policy["execution_permissions"] & 1:
                        continue
                    features = self._state.account_features.get(owner, {})
                    current = bot_runtime(features, policy["bot_id"], policy["configuration_revision"])
                    if current is None:
                        continue
                except ServiceError:
                    # An unavailable bot connection never prevents an ordinary message.
                    continue
                selected = [message for message in messages if self._chat.is_business_text(message)
                            or (current["photo_access"] and self._chat.is_business_photo(message))
                            or (current["file_access"] and self._chat.is_business_file(message))
                            or (current["voice_access"] and self._chat.is_business_voice(message))
                            or (current["music_access"] and self._chat.is_business_music(message))
                            or (current["video_access"] and self._chat.is_business_video(message))
                            or (current["video_note_access"] and self._chat.is_business_video_note(message))
                            or (current["animation_access"] and self._chat.is_business_animation(message))
                            or (current["sticker_access"] and self._chat.is_business_sticker(message))]
                if not selected:
                    continue
                previous[owner] = features
                updated = deepcopy(current)
                if updated["next_event_id"] > MAX_RUNTIME_REVISION - len(selected):
                    self._state.account_features[owner] = {
                        key: value for key, value in features.items() if key != BUSINESS_BOT_RUNTIME_FEATURE}
                    continue
                for message in selected:
                    updated["next_event_id"] += 1
                    updated["events"].append({"event_id": updated["next_event_id"],
                        "conversation_id": conversation.conversation_id, "message_id": message["message_id"]})
                self._state.account_features[owner] = {**features, BUSINESS_BOT_RUNTIME_FEATURE: updated}
        try:
            yield
        except BaseException:
            for owner, features in previous.items():
                self._state.account_features[owner] = features
            raise

    @contextmanager
    def stage_message_edit(self, conversation: ConversationRecord, previous: dict, message: dict) -> Iterator[None]:
        """Stage references only; the canonical edit transaction owns the save."""
        saved_features = {}
        changed = (previous.get("text") != message.get("text")
                   or previous.get("formatting") != message.get("formatting"))
        if (changed and self._bots.execution_enabled and conversation.effective_peer_kind == "user"
                and self._chat.is_business_text(previous) and self._chat.is_business_text(message)):
            for owner in conversation.participant_user_ids:
                try:
                    policy = self._chats.get(owner, conversation.conversation_id)
                    if not policy["execution_permissions"] & 1:
                        continue
                    features = self._state.account_features.get(owner, {})
                    current = bot_runtime(features, policy["bot_id"], policy["configuration_revision"])
                    if current is None or not current["edit_access"] or not any(
                            event["conversation_id"] == conversation.conversation_id
                            and event["message_id"] == message["message_id"] for event in current["events"]):
                        continue
                    if self._chat.business_edited_text_message(
                            conversation.conversation_id, owner, message["message_id"]) is None:
                        continue
                except ServiceError:
                    # An unavailable Bot must not prevent an ordinary owner/peer edit.
                    continue
                saved_features[owner] = features
                if current["next_edit_event_id"] == MAX_RUNTIME_REVISION:
                    self._state.account_features[owner] = {
                        key: value for key, value in features.items() if key != BUSINESS_BOT_RUNTIME_FEATURE}
                    continue
                updated = deepcopy(current)
                updated["next_edit_event_id"] += 1
                updated["edit_events"].append({"event_id": updated["next_edit_event_id"],
                    "conversation_id": conversation.conversation_id, "message_id": message["message_id"]})
                self._state.account_features[owner] = {**features, BUSINESS_BOT_RUNTIME_FEATURE: updated}
        try:
            yield
        except BaseException:
            for owner, features in saved_features.items():
                self._state.account_features[owner] = features
            raise

    @contextmanager
    def stage_message_deletions(self, conversation: ConversationRecord, messages: list[dict],
                                actor: str, for_everyone: bool) -> Iterator[None]:
        """Observe eligible IDs before removal, inside the canonical transaction."""
        previous = {}
        try:
            if self._bots.execution_enabled and conversation.effective_peer_kind == "user":
                for owner in conversation.participant_user_ids:
                    if not for_everyone and actor != owner:
                        continue
                    try:
                        policy = self._chats.get(owner, conversation.conversation_id)
                        if not policy["execution_permissions"] & 1:
                            continue
                        features = self._state.account_features.get(owner, {})
                        current = bot_runtime(features, policy["bot_id"], policy["configuration_revision"])
                        if current is None or not (
                                current["deletion_event_access"] or current["media_deletion_event_access"]):
                            continue
                        observed = {event["message_id"] for event in current["events"]
                                    if event["conversation_id"] == conversation.conversation_id}
                        text_ids = [message["message_id"] for message in messages
                                    if current["deletion_event_access"] and message["message_id"] in observed
                                    and self._chat.business_edited_text_message(
                                        conversation.conversation_id, owner, message["message_id"]) is not None]
                        media_ids = [message["message_id"] for message in messages
                                     if current["media_deletion_event_access"] and message["message_id"] in observed
                                     and self._media_removal_observable(
                                         current, conversation.conversation_id, owner, message)]
                    except ServiceError:
                        # An unavailable Bot must not prevent ordinary deletion.
                        continue
                    if not text_ids and not media_ids:
                        continue
                    previous[owner] = features
                    updated = deepcopy(current)
                    for counter, references, identifiers in (
                            ("next_deletion_event_id", "deletion_events", text_ids),
                            ("next_media_deletion_event_id", "media_deletion_events", media_ids)):
                        if updated[counter] > MAX_RUNTIME_REVISION - len(identifiers):
                            self._state.account_features[owner] = {
                                key: value for key, value in features.items() if key != BUSINESS_BOT_RUNTIME_FEATURE}
                            break
                        for identifier in identifiers:
                            updated[counter] += 1
                            updated[references].append({"event_id": updated[counter],
                                "conversation_id": conversation.conversation_id, "message_id": identifier})
                    else:
                        self._state.account_features[owner] = {**features, BUSINESS_BOT_RUNTIME_FEATURE: updated}
            yield
        except BaseException:
            for owner, features in previous.items():
                self._state.account_features[owner] = features
            raise

    def delete_messages(self, actor: str, request: BusinessBotDeleteMessagesRequestPayload
                        ) -> tuple[dict, MessageDeleteBatchResponsePayload | None]:
        return self._delete_messages(actor, request, 8)

    def delete_received_messages(self, actor: str, request: BusinessBotDeleteMessagesRequestPayload
                                 ) -> tuple[dict, MessageDeleteBatchResponsePayload | None]:
        return self._delete_messages(actor, request, 16)

    def _delete_messages(self, actor: str, request: BusinessBotDeleteMessagesRequestPayload,
                         permission: int) -> tuple[dict, MessageDeleteBatchResponsePayload | None]:
        with self._chat.message_mutation():
            settings, runtime = self._connection(actor, request.owner_user_id, request.connection_id)
            if (not valid_runtime_text(request.conversation_id, 128)
                    or not valid_deletion_request_id(request.request_id)
                    or type(request.pause_revision) is not int
                    or not 0 <= request.pause_revision <= MAX_RUNTIME_REVISION
                    or not isinstance(request.message_ids, list) or not 1 <= len(request.message_ids) <= 100
                    or any(not valid_runtime_text(identifier, 256) for identifier in request.message_ids)
                    or len(set(request.message_ids)) != len(request.message_ids)):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            policy = self._chats.get(request.owner_user_id, request.conversation_id)
            if request.pause_revision != policy["pause_revision"]:
                raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT,
                                   "Bot chat controls changed on another device.")
            if not policy["execution_permissions"] & permission:
                raise self._denied()
            fingerprint = MessageDeletionReceipts.fingerprint(
                request.conversation_id, request.message_ids, True)
            selected = sorted(request.message_ids)
            previous = runtime["deletions"].get(request.request_id)
            if previous is not None:
                if (previous["fingerprint"] != fingerprint
                        or previous["conversation_id"] != request.conversation_id
                        or previous["message_ids"] != selected or previous["permissions"] != permission):
                    raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT,
                                       "This bot request was already used for another deletion.")
                return self._deletion_value(actor, settings, policy, request, True), None
            if len(runtime["deletions"]) >= MAX_BOT_DELETION_RECEIPTS:
                raise ServiceError(ErrorCode.RATE_LIMITED,
                                   "Too many deletions in this bot connection. Reconnect to continue.")
            for identifier in request.message_ids:
                target = (self._chat.business_received_message(
                    request.conversation_id, request.owner_user_id, identifier, policy["peer_user_id"]
                ) if permission == 16 else self._chat.business_sent_message(
                    request.conversation_id, request.owner_user_id, identifier, actor))
                if target is None:
                    raise self._denied()

            @contextmanager
            def receipt_scope() -> Iterator[None]:
                features = self._state.account_features.get(request.owner_user_id, {})
                active = bot_runtime(features, actor, settings["revision"])
                if active is None:
                    raise self._denied()
                updated = deepcopy(active)
                updated["deletions"][request.request_id] = {
                    "conversation_id": request.conversation_id, "message_ids": selected,
                    "fingerprint": fingerprint, "permissions": permission,
                }
                self._state.account_features[request.owner_user_id] = {
                    **features, BUSINESS_BOT_RUNTIME_FEATURE: updated}
                try:
                    yield
                except BaseException:
                    self._state.account_features[request.owner_user_id] = features
                    raise

            deleted = self._chat.delete_messages(conversation_id=request.conversation_id,
                actor_user_id=request.owner_user_id, message_ids=request.message_ids,
                for_everyone=True, request_id=request.request_id, _receipt_scope=receipt_scope,
                _received_sender_user_id=policy["peer_user_id"] if permission == 16 else None)
            return self._deletion_value(actor, settings, policy, request, False), deleted

    def _deletion_value(self, actor: str, settings: dict, policy: dict,
                        request: BusinessBotDeleteMessagesRequestPayload, replayed: bool) -> dict:
        return {"bot_user_id": actor, **self._connection_value(request.owner_user_id, settings),
            "conversation_id": request.conversation_id, "peer_user_id": policy["peer_user_id"],
            "request_id": request.request_id, "deleted_message_ids": list(request.message_ids),
            "for_everyone": True, "replayed": replayed}

    def mark_read(self, actor: str, request: BusinessBotMarkReadRequestPayload
                  ) -> tuple[dict, MessageReadUpdatePayload]:
        with self._chat.message_mutation():
            settings, runtime = self._connection(actor, request.owner_user_id, request.connection_id)
            if (not valid_runtime_text(request.conversation_id, 128)
                    or not valid_runtime_text(request.message_id, 256)
                    or type(request.pause_revision) is not int
                    or not 0 <= request.pause_revision <= MAX_RUNTIME_REVISION):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            policy = self._chats.get(request.owner_user_id, request.conversation_id)
            if request.pause_revision != policy["pause_revision"]:
                raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT,
                                   "Bot chat controls changed on another device.")
            if not policy["execution_permissions"] & 4 or not any(
                event["conversation_id"] == request.conversation_id
                and event["message_id"] == request.message_id for event in runtime["events"]
            ):
                raise self._denied()
            message = self._chat.business_text_message(
                request.conversation_id, request.owner_user_id, request.message_id)
            if message is None:
                for kind in _MEDIA_CONTENT_KINDS:
                    if runtime[kind + "_access"]:
                        message = self._read_observed_message(
                            kind, request.conversation_id, request.owner_user_id, request.message_id)
                        if message is not None:
                            break
            if (message is None or message["sender_user_id"] != policy["peer_user_id"]
                    or message.get("business_bot")):
                raise self._denied()
            conversation = self._state.conversations[request.conversation_id]
            before = conversation.read_markers.get(request.owner_user_id)
            marked = request.conversation_id in self._state.conversation_unread_marks.get(
                request.owner_user_id, ())
            update = self._chat.mark_read(conversation_id=request.conversation_id,
                reader_user_id=request.owner_user_id, message_id=request.message_id)
            return {"bot_user_id": actor, **self._connection_value(request.owner_user_id, settings),
                "conversation_id": request.conversation_id, "peer_user_id": policy["peer_user_id"],
                "message_id": request.message_id, "last_read_message_id": update.last_read_message_id,
                "changed": marked or before != update.last_read_message_id}, update

    def reply(self, actor: str, request: BusinessBotReplyRequestPayload) -> tuple[dict, MessageDeliverPayload | None]:
        with self._chat.message_mutation():
            settings, runtime = self._connection(actor, request.owner_user_id, request.connection_id)
            identifier = validate_send_request_id(request.request_id)
            try:
                text_size = len(request.text.encode("utf-16-le")) if isinstance(request.text, str) else 0
            except UnicodeError:
                text_size = 0
            if (not identifier or not text_size or text_size > 8192 or not request.text.strip()
                    or any(ord(char) < 32 and char not in "\r\n\t" for char in request.text)
                    or not valid_runtime_text(request.reply_to_message_id, 256, empty=True)
                    or type(request.pause_revision) is not int
                    or not 0 <= request.pause_revision <= MAX_RUNTIME_REVISION):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            policy = self._chats.get(request.owner_user_id, request.conversation_id)
            if request.pause_revision != policy["pause_revision"]:
                raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT, "Bot chat controls changed on another device.")
            if not policy["execution_permissions"] & 2:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED,
                    "Text replies require enabled chat access and an incoming message in the last 24 hours.")
            fingerprint = intent_fingerprint({"conversation_id": request.conversation_id,
                "text": request.text, "reply_to_message_id": request.reply_to_message_id})
            previous = runtime["receipts"].get(identifier)
            if previous is not None:
                if (previous["fingerprint"] != fingerprint
                        or previous["conversation_id"] != request.conversation_id):
                    raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT,
                                       "This bot request was already used for another message.")
                message_id = previous["message_id"]
                message = self._chat.business_text_message(
                    request.conversation_id, request.owner_user_id, message_id)
                return self._reply_value(actor, settings, policy, request, message_id, message, True), None
            if request.reply_to_message_id and not any(
                event["conversation_id"] == request.conversation_id
                and event["message_id"] == request.reply_to_message_id for event in runtime["events"]
            ):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            identity = self._principal(actor)
            author = {key: identity[key] for key in ("id", "name", "username")}

            @contextmanager
            def receipt_scope(message: dict) -> Iterator[None]:
                features = self._state.account_features.get(request.owner_user_id, {})
                active = bot_runtime(features, actor, settings["revision"])
                if active is None:
                    raise self._denied()
                updated = deepcopy(active)
                updated["receipts"][identifier] = {"conversation_id": request.conversation_id,
                    "message_id": message["message_id"], "fingerprint": fingerprint}
                self._state.account_features[request.owner_user_id] = {
                    **features, BUSINESS_BOT_RUNTIME_FEATURE: updated}
                try:
                    yield
                except BaseException:
                    self._state.account_features[request.owner_user_id] = features
                    raise

            delivery = self._chat.send_business_text(
                request.conversation_id, request.owner_user_id, request.text,
                request.reply_to_message_id, author, receipt_scope)
            message = self._chat.business_text_message(
                request.conversation_id, request.owner_user_id, delivery.message_id)
            return self._reply_value(actor, settings, policy, request, delivery.message_id, message, False), delivery

    def _reply_value(self, actor: str, settings: dict, policy: dict,
                     request: BusinessBotReplyRequestPayload, message_id: str,
                     message: dict | None, replayed: bool) -> dict:
        return {"bot_user_id": actor, **self._connection_value(request.owner_user_id, settings),
            "conversation_id": request.conversation_id, "peer_user_id": policy["peer_user_id"],
            "request_id": request.request_id, "message_id": message_id, "replayed": replayed,
            "message": self._message_value(message) if message is not None and not replayed else None}
