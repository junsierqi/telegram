"""Account-owned short audio catalogue with transactional policy references."""
from __future__ import annotations

import base64
import binascii
from copy import deepcopy
from dataclasses import asdict
import hashlib
import time
from typing import Callable
import uuid

from ..notification_tones import NotificationToneLimits, NotificationToneRecord
from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState
from .attachment_store import AttachmentBlobStore
from .chat import ChatService
from .notification_audio import NotificationAudioDecoder


class NotificationTonesService:
    def __init__(
        self, state: InMemoryState, store: AttachmentBlobStore, chat: ChatService, *,
        decoder: NotificationAudioDecoder | None = None,
        limits: NotificationToneLimits | None = None,
        clock: Callable[[], float] = time.time,
    ) -> None:
        self._state = state
        self._store = store
        self._chat = chat
        self._decoder = decoder or NotificationAudioDecoder()
        self._limits = limits or NotificationToneLimits()
        self._clock = clock
        bounds = ((self._limits.max_size_bytes, 100 * 1024),
                  (self._limits.max_duration_ms, 5000), (self._limits.max_saved_count, 100))
        if any(type(value) is not int or not 0 < value <= maximum for value, maximum in bounds):
            raise ValueError("Invalid notification tone limits.")

    @property
    def upload_available(self) -> bool:
        return self._store.enabled and self._decoder.available

    def _require_user(self, user_id: str) -> None:
        if user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)

    @staticmethod
    def _check_id(tone_id: str) -> None:
        if (not isinstance(tone_id, str) or not tone_id.startswith("tone_") or len(tone_id) != 37
                or any(character not in "0123456789abcdef" for character in tone_id[5:])):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)

    def _owned(self, user_id: str, tone_id: str) -> NotificationToneRecord:
        self._check_id(tone_id)
        record = self._state.notification_tones.get(tone_id)
        if record is None or record.user_id != user_id:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_NOT_FOUND)
        return record

    def _revision(self, user_id: str) -> int:
        return self._state.account_settings.get(user_id, {}).get("notification_tones_revision", 0)

    def _catalog(self, user_id: str) -> dict:
        records = sorted(
            (record for record in self._state.notification_tones.values() if record.user_id == user_id),
            key=lambda record: (record.created_at_ms, record.tone_id), reverse=True,
        )
        return {
            "revision": self._revision(user_id), "tones": [record.descriptor() for record in records],
            "limits": asdict(self._limits), "upload_available": self.upload_available,
        }

    def list(self, user_id: str) -> dict:
        with self._state.account_settings_lock:
            self._require_user(user_id)
            return self._catalog(user_id)

    def get(self, user_id: str, tone_id: str) -> dict:
        with self._state.account_settings_lock:
            self._require_user(user_id)
            record = self._owned(user_id, tone_id)
            try:
                content = self._store.get(record.storage_key)
            except (OSError, ValueError):
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_NOT_FOUND) from None
            if (len(content) != record.size_bytes or len(content) > self._limits.max_size_bytes
                    or hashlib.sha256(content).hexdigest() != record.sha256):
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_NOT_FOUND)
            return {"tone": record.descriptor(), "content_b64": base64.b64encode(content).decode("ascii")}

    def _decode_content(self, value: str) -> bytes:
        if not isinstance(value, str) or not value:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        if len(value) > ((self._limits.max_size_bytes + 2) // 3) * 4:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_TOO_BIG)
        try:
            content = base64.b64decode(value, validate=True)
        except (ValueError, binascii.Error):
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID) from None
        if len(content) > self._limits.max_size_bytes:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_TOO_BIG)
        return content

    @staticmethod
    def _check_name(file_name: str) -> None:
        if (not isinstance(file_name, str) or not file_name.strip()
                or any(character in file_name for character in ("\0", "/", "\\", "\r", "\n"))):
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        try:
            if len(file_name.encode("utf-8")) > 255:
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        except UnicodeEncodeError:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID) from None

    def upload(self, user_id: str, file_name: str, mime_type: str, content_b64: str) -> tuple[dict, bool]:
        self._require_user(user_id)
        if mime_type != "audio/mpeg":
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        return self._save(user_id, file_name, mime_type, self._decode_content(content_b64))

    def save_message(self, user_id: str, conversation_id: str, message_id: str) -> tuple[dict, bool]:
        self._require_user(user_id)
        if (not isinstance(conversation_id, str) or not conversation_id
                or not isinstance(message_id, str) or not message_id):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        conversation = self._state.conversations.get(conversation_id)
        if conversation is None or not self._chat.conversation_visible(user_id, conversation_id):
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        hidden = self._chat.hidden_message_ids(conversation_id, user_id)
        message = next((row for row in conversation.messages if row["message_id"] == message_id), None)
        if (not message or message.get("deleted") or message_id in hidden
                or (message.get("expires_at_ms") and message["expires_at_ms"] <= int(self._clock() * 1000))
                or message.get("ttl_seconds")
                or (message.get("scheduled") and message.get("sender_user_id") != user_id)):
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        document = message.get("document_media", {})
        if not isinstance(document, dict) or document.get("kind") not in ("voice", "music"):
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        attachment_id = message.get("attachment_id", "")
        attachment = self._state.attachments.get(attachment_id)
        if attachment is None:
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
        if attachment.size_bytes > self._limits.max_size_bytes:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_TOO_BIG)
        fetched = self._chat.fetch_attachment(attachment_id=attachment_id, requester_user_id=user_id)
        return self._save(user_id, attachment.filename, attachment.mime_type,
                          self._decode_content(fetched.content_b64))

    def _save(self, user_id: str, file_name: str, mime_type: str, content: bytes) -> tuple[dict, bool]:
        self._check_name(file_name)
        if not self.upload_available:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE)
        duration = self._decoder.duration_ms(content, mime_type, self._limits)
        digest = hashlib.sha256(content).hexdigest()
        with self._state.account_settings_lock:
            self._require_user(user_id)
            for record in self._state.notification_tones.values():
                if record.user_id == user_id and record.sha256 == digest:
                    return {"tone": record.descriptor(), "catalog": self._catalog(user_id)}, False
            if sum(record.user_id == user_id for record in self._state.notification_tones.values()) >= self._limits.max_saved_count:
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_LIMIT)
            revision = self._revision(user_id)
            if revision >= 2_147_483_647:
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE)
            tone_id = "tone_" + uuid.uuid4().hex
            try:
                storage_key = self._store.put(tone_id, content)
            except (OSError, ValueError):
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE) from None
            record = NotificationToneRecord(tone_id, user_id, file_name, mime_type, len(content), duration,
                                            digest, storage_key, int(self._clock() * 1000))
            previous = self._state.account_settings.get(user_id)
            with self._state.persistence_guard():
                self._state.notification_tones[tone_id] = record
                self._state.account_settings[user_id] = {**(previous or {}), "notification_tones_revision": revision + 1}
                try:
                    self._state.save_runtime_state()
                except Exception:
                    self._state.notification_tones.pop(tone_id)
                    self._restore_settings(user_id, previous)
                    try:
                        self._store.discard(storage_key)
                    except OSError:
                        pass
                    raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE) from None
            return {"tone": record.descriptor(), "catalog": self._catalog(user_id)}, True

    def _restore_settings(self, user_id: str, previous: dict | None) -> None:
        if previous is None:
            self._state.account_settings.pop(user_id, None)
        else:
            self._state.account_settings[user_id] = previous

    def delete(self, user_id: str, tone_id: str) -> tuple[dict, bool, bool]:
        self._check_id(tone_id)
        with self._state.account_settings_lock:
            self._require_user(user_id)
            record = self._state.notification_tones.get(tone_id)
            if record is None or record.user_id != user_id:
                return self._catalog(user_id), False, False
            previous = self._state.account_settings.get(user_id)
            updated = deepcopy(previous or {})
            revision = self._revision(user_id)
            if revision >= 2_147_483_647:
                raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE)
            updated["notification_tones_revision"] = revision + 1
            rules = updated.get("notification_rules", {})
            references_changed = False
            for category, selected in list(rules.get("category_tones", {}).items()):
                if selected == tone_id:
                    rules["category_tones"].pop(category)
                    references_changed = True
            for exception in rules.get("exceptions", {}).values():
                if exception.get("tone_id") == tone_id:
                    exception.pop("tone_id")
                    references_changed = True
            if references_changed:
                if rules.get("revision", 0) >= 2_147_483_647:
                    raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE)
                rules["revision"] = rules.get("revision", 0) + 1
            with self._state.persistence_guard():
                self._state.notification_tones.pop(tone_id)
                self._state.account_settings[user_id] = updated
                try:
                    self._state.save_runtime_state()
                except Exception:
                    self._state.notification_tones[tone_id] = record
                    self._restore_settings(user_id, previous)
                    raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE) from None
            try:
                self._store.discard(record.storage_key)
            except OSError:
                pass
            return self._catalog(user_id), True, references_changed
