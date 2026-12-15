from __future__ import annotations

import hashlib
import json
import re
import unicodedata
from collections.abc import Callable
from contextlib import AbstractContextManager
from dataclasses import dataclass, replace
from uuid import uuid4

from ..protocol import ErrorCode, QuickReplyRequestPayload, ServiceError
from ..state import InMemoryState
from ..message_sends import (
    MEDIA_GROUP_MAX_ITEMS, new_media_group_id, optional_media_group_id, photo_group_sizes,
    validate_send_request_id,
)
from .attachment_uploads import MAX_CHUNKED_UPLOAD_BYTES
from .rich_text import normalize_rich_text
from .quick_reply_media import MEDIA_FEATURE, QuickReplyMediaService, quick_reply_media_ids
from .sticker_library import StickerLibraryService


UPLOAD_RECEIPTS_FEATURE = "quick_reply_upload_receipts"


@dataclass(frozen=True, slots=True)
class MediaUploadCommit:
    filename: str
    contents: bytes
    request_id: str
    fingerprint: str
    kind: str
    mime_type: str


@dataclass(frozen=True, slots=True)
class PhotoBatchPart:
    filename: str
    size_bytes: int
    text: str
    formatting: dict


@dataclass(frozen=True, slots=True)
class PhotoBatchUploadCommit:
    photos: tuple[tuple[PhotoBatchPart, bytes], ...]
    request_id: str
    fingerprint: str
    grouped: bool = False


class QuickReplyService:
    def __init__(self, state: InMemoryState, stickers: StickerLibraryService,
                 media: QuickReplyMediaService, *,
                 mutation_guard: Callable[[], AbstractContextManager[None]]) -> None:
        self._state = state
        self._stickers = stickers
        self._media = media
        self._mutation_guard = mutation_guard

    def list(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            replies = features.get("quick_replies", {})
            return {
                "premium": bool(features.get("premium")),
                "shortcuts": [
                    {"id": identifier, "name": reply["name"], "count": len(reply["messages"])}
                    for identifier, reply in sorted(replies.items(), key=lambda entry: entry[1]["ordinal"])
                ],
            }

    def get(self, actor: str, identifier: str) -> dict:
        if not isinstance(identifier, str) or len(identifier) > 64:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut ID.")
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            reply = features.get("quick_replies", {}).get(identifier)
            if reply is None:
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND)
            return self._descriptor(identifier, reply, bool(features.get("premium")))

    def for_send(self, actor: str, identifier: str, revision: int, send_key: str) -> dict:
        if (type(revision) is not int or revision < 2 or not isinstance(send_key, str)
                or not re.fullmatch(r"[0-9a-f]{32}", send_key)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut send request.")
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            reply = self.get(actor, identifier)
            if not reply["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Sending quick replies requires Premium.")
            if reply["revision"] != revision:
                raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "The shortcut was changed on another device.")
            return {**reply, "messages": self._messages_with_content(actor, reply["messages"])}

    def for_automation(self, actor: str, identifier: str) -> list[dict]:
        # The selecting rule holds this lock while checking its captured revisions.
        with self._state.account_settings_lock:
            return self._messages_with_content(actor, self.get(actor, identifier)["messages"])

    def _messages_with_content(self, actor: str, messages: list[dict]) -> list[dict]:
        result = []
        for message in messages:
            if message.get("sticker"):
                fetched = self._stickers.fetch_template(actor, message["sticker"]["id"])
                result.append({**message, "sticker_content_b64": fetched.content_b64})
            elif media := (message.get("gif") or message.get("photo") or message.get("file")
                           or message.get("voice") or message.get("video_note")):
                fetched = self._media.fetch(actor, media["attachment_id"])
                if fetched is None:
                    raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
                kind = next(kind for kind in ("gif", "photo", "file", "voice", "video_note") if message.get(kind))
                key = kind + "_content_b64"
                result.append({**message, key: fetched.content_b64})
            else:
                result.append(message)
        return result

    @staticmethod
    def _validate_request(request: QuickReplyRequestPayload) -> None:
        operation, identifier = request.operation, request.id
        if (not isinstance(operation, str) or not isinstance(identifier, str) or len(identifier) > 64
                or type(request.revision) is not int or not isinstance(request.message_id, str)
                or len(request.message_id) > 64):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut operation.")

    def update(self, actor: str, request: QuickReplyRequestPayload) -> dict:
        self._validate_request(request)
        with (self._state.gif_libraries_lock, self._state.sticker_libraries_lock,
              self._mutation_guard()):
            return self._update_locked(actor, request)

    def _update_context(self, actor: str, request: QuickReplyRequestPayload) -> tuple[dict, dict, str | None, dict | None]:
        operation, identifier = request.operation, request.id
        previous = self._state.account_features.get(actor, {})
        if not previous.get("premium"):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Quick replies require Premium.")
        replies = dict(previous.get("quick_replies", {}))
        name = None
        current = None
        if operation in ("create", "rename"):
            name = self._name(request.name)
            match = next((key for key, item in replies.items() if item["name"] == name), None)
            if match is not None and (operation == "create" or match != identifier):
                raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "This shortcut name already exists.")

        if operation == "create":
            if (request.revision != 1 or identifier in replies
                    or not re.fullmatch(r"local:[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", identifier)):
                raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "Open the shortcut again before editing.")
            if len(replies) >= 100:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "You can save up to 100 shortcuts.")
        else:
            current = replies.get(identifier)
            if current is None:
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND)
            if current["revision"] != request.revision:
                raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "The shortcut was changed on another device.")
        return previous, replies, name, current

    def _update_locked(self, actor: str, request: QuickReplyRequestPayload,
                       media_upload: MediaUploadCommit | None = None,
                       photo_batch: PhotoBatchUploadCommit | None = None) -> dict:
        operation, identifier = request.operation, request.id
        previous, replies, name, current = self._update_context(actor, request)
        prepared_media = []
        batch_messages = None
        if photo_batch is not None:
            if media_upload is not None or operation not in ("create", "append"):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            self._require_append_capacity(current["messages"] if current else [],
                                          len(photo_batch.photos))
            batch_messages = []
            for part, contents in photo_batch.photos:
                message, asset = self._message(
                    actor, replace(request, text=part.text, formatting=part.formatting),
                    uuid4().hex, MediaUploadCommit(
                        part.filename, contents, photo_batch.request_id,
                        photo_batch.fingerprint, "photo", "image/png",
                    ),
                )
                assert asset is not None
                batch_messages.append(message)
                prepared_media.append(asset)
            if photo_batch.grouped:
                used = set(photo_group_sizes(current["messages"] if current else []))
                for start in range(0, len(batch_messages), MEDIA_GROUP_MAX_ITEMS):
                    members = batch_messages[start:start + MEDIA_GROUP_MAX_ITEMS]
                    if len(members) < 2:
                        continue
                    group_id = optional_media_group_id(new_media_group_id())
                    if not group_id or group_id in used:
                        raise ServiceError(ErrorCode.UNKNOWN, "The photo group could not be created.")
                    used.add(group_id)
                    for message in members:
                        message["grouped_id"] = group_id

        if operation == "create":
            if batch_messages is None:
                message, asset = self._message(actor, request, uuid4().hex, media_upload)
                messages = [message]
                if asset is not None:
                    prepared_media.append(asset)
            else:
                messages = batch_messages
            ordinal = max((item["ordinal"] for item in replies.values()), default=0) + 1
            reply = {"name": name, "revision": 2, "messages": messages, "ordinal": ordinal}
            replies[identifier] = reply
        else:
            assert current is not None
            if operation == "delete":
                del replies[identifier]
                reply = {"name": current["name"], "revision": request.revision + 1,
                         "messages": [], "deleted": True}
            elif operation == "rename":
                reply = {**current, "name": name, "revision": request.revision + 1}
                replies[identifier] = reply
            else:
                if batch_messages is None:
                    messages, asset = self._edit_messages(
                        actor, current["messages"], request, media_upload,
                    )
                    if asset is not None:
                        prepared_media.append(asset)
                else:
                    messages = [*current["messages"], *batch_messages]
                reply = {**current, "messages": messages, "revision": request.revision + 1}
                if messages:
                    replies[identifier] = reply
                else:
                    del replies[identifier]
                    reply["deleted"] = True

        photo_group_sizes(reply["messages"])
        if (photo_batch is not None
                and len(json.dumps(reply["messages"], ensure_ascii=False).encode("utf-8")) > 256_000):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "The shortcut is too large.")
        features = {**previous, "quick_replies": replies}
        upload = photo_batch or media_upload
        if upload is not None:
            receipts = dict(previous.get(UPLOAD_RECEIPTS_FEATURE, {}))
            receipt = {"id": identifier, "fingerprint": upload.fingerprint}
            if photo_batch is not None:
                assert batch_messages is not None
                receipt["photo_ids"] = [message["photo"]["id"] for message in batch_messages]
                if photo_batch.grouped:
                    receipt["group_ids"] = list(dict.fromkeys(
                        message["grouped_id"] for message in batch_messages if message.get("grouped_id")
                    ))
            else:
                assert media_upload is not None
                receipt[media_upload.kind + "_id"] = reply["messages"][-1][media_upload.kind]["id"]
            receipts[upload.request_id] = receipt
            features[UPLOAD_RECEIPTS_FEATURE] = receipts

        assets = dict(previous.get(MEDIA_FEATURE, {}))
        published = []
        try:
            for asset in prepared_media:
                stored = self._media.publish(asset)
                published.append(stored)
                assets[stored["id"]] = stored
        except Exception as error:
            self._media.discard(published)
            if isinstance(error, ServiceError):
                raise
            raise ServiceError(ErrorCode.UNKNOWN, "The template media could not be stored.") from None
        retained = quick_reply_media_ids(features)
        retired = [asset for identifier, asset in assets.items() if identifier not in retained]
        assets = {identifier: asset for identifier, asset in assets.items() if identifier in retained}
        if assets:
            features[MEDIA_FEATURE] = assets
        else:
            features.pop(MEDIA_FEATURE, None)
        self._state.account_features[actor] = features
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.account_features[actor] = previous
            self._media.discard(published)
            raise ServiceError(ErrorCode.UNKNOWN, "The shortcut could not be saved.") from None
        self._media.discard(retired)
        return self._descriptor(identifier, reply, True)

    def _media_upload_request(self, request: QuickReplyRequestPayload,
                              request_id: str) -> QuickReplyRequestPayload:
        self._validate_request(request)
        if (not validate_send_request_id(request_id) or request.operation not in ("create", "append")
                or request.message_id != "" or request.message_ids != []
                or any(value != "" for value in (
                    request.sticker_id, request.gif_id, request.photo_id, request.file_id, request.voice_id,
                    request.video_note_id,
                ))):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid media template upload.")
        return replace(request, name=self._name(request.name) if request.operation == "create" else "",
                       formatting=self._caption(request), message_ids=[])

    def prepare_photo_upload(self, actor: str, request: QuickReplyRequestPayload,
                             request_id: str) -> QuickReplyRequestPayload:
        return self.prepare_media_upload(actor, request, request_id)

    def prepare_media_upload(self, actor: str, request: QuickReplyRequestPayload,
                             request_id: str) -> QuickReplyRequestPayload:
        normalized = self._media_upload_request(request, request_id)
        with self._state.account_settings_lock, self._state.persistence_guard():
            receipt = self._state.account_features.get(actor, {}).get(
                UPLOAD_RECEIPTS_FEATURE, {},
            ).get(request_id)
            if receipt is not None:
                if receipt["id"] != normalized.id:
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "This upload key belongs to another template.")
            else:
                _, _, _, current = self._update_context(actor, normalized)
                if current is not None:
                    self._require_append_capacity(current["messages"])
        return normalized

    def complete_photo_upload(self, actor: str, request: QuickReplyRequestPayload,
                              request_id: str, filename: str, contents: bytes) -> dict:
        return self.complete_media_upload(actor, request, request_id, filename, contents,
                                          kind="photo", mime_type="image/png")

    def complete_media_upload(self, actor: str, request: QuickReplyRequestPayload,
                              request_id: str, filename: str, contents: bytes, *,
                              kind: str, mime_type: str) -> dict:
        if kind not in ("photo", "file", "voice", "video_note"):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        normalized = self._media_upload_request(request, request_id)
        if kind in ("voice", "video_note") and (normalized.text or normalized.formatting != {"spans": [], "blocks": []}):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Recordings cannot have a caption.")
        identity = {
            "id": normalized.id, "operation": normalized.operation, "revision": normalized.revision,
            "name": normalized.name, "text": normalized.text, "formatting": normalized.formatting,
            "filename": filename, "mime_type": mime_type, "size_bytes": len(contents),
            "sha256": hashlib.sha256(contents).hexdigest(),
        }
        # Retain historical media fingerprints; each explicit recording intent has
        # its own destination and cannot reuse another upload purpose's receipt.
        if kind != "photo":
            identity["kind"] = kind
        fingerprint = hashlib.sha256(json.dumps(
            identity, ensure_ascii=False, sort_keys=True, separators=(",", ":"),
        ).encode("utf-8")).hexdigest()
        with (self._state.gif_libraries_lock, self._state.sticker_libraries_lock,
              self._mutation_guard()):
            receipts = self._state.account_features.get(actor, {}).get(UPLOAD_RECEIPTS_FEATURE, {})
            receipt = receipts.get(request_id)
            replayed = receipt is not None
            if receipt is not None:
                if receipt["fingerprint"] != fingerprint:
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "This upload key has different content.")
                # Read current state, including removals. A deleted shortcut
                # must fail rather than be created again by a delayed retry.
                reply = self.get(actor, normalized.id)
            else:
                reply = self._update_locked(actor, normalized,
                    MediaUploadCommit(filename, contents, request_id, fingerprint, kind, mime_type))
                receipt = self._state.account_features[actor][UPLOAD_RECEIPTS_FEATURE][request_id]
            return {**reply, "upload_request_id": request_id, "uploaded_" + kind + "_id": receipt[kind + "_id"],
                    "replayed": replayed}

    def prepare_photo_batch_upload(
        self, actor: str, request: QuickReplyRequestPayload, request_id: str, files: list[dict],
    ) -> tuple[QuickReplyRequestPayload, tuple[PhotoBatchPart, ...]]:
        return self._prepare_photo_batch_upload(actor, request, request_id, files, grouped=False)

    def prepare_photo_album_upload(
        self, actor: str, request: QuickReplyRequestPayload, request_id: str, files: list[dict],
    ) -> tuple[QuickReplyRequestPayload, tuple[PhotoBatchPart, ...]]:
        return self._prepare_photo_batch_upload(actor, request, request_id, files, grouped=True)

    def _prepare_photo_batch_upload(
        self, actor: str, request: QuickReplyRequestPayload, request_id: str,
        files: list[dict], *, grouped: bool,
    ) -> tuple[QuickReplyRequestPayload, tuple[PhotoBatchPart, ...]]:
        normalized = self._media_upload_request(request, request_id)
        if normalized.text or normalized.formatting != {"spans": [], "blocks": []}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Use a caption for each photo.")
        if not isinstance(files, list) or not 2 <= len(files) <= 20:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose between 2 and 20 photos.")
        parts = []
        for value in files:
            if (not isinstance(value, dict)
                    or set(value) - {"filename", "mime_type", "size_bytes", "text", "formatting"}):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid photo list.")
            filename, size_bytes = value.get("filename"), value.get("size_bytes")
            self._media.validate_photo_metadata(
                filename, value.get("mime_type", "image/png"), size_bytes,
            )
            text = value.get("text", "")
            formatting = self._caption(replace(
                normalized, text=text, formatting=value.get("formatting"),
            ))
            parts.append(PhotoBatchPart(filename, size_bytes, text, formatting))
        if sum(part.size_bytes for part in parts) > MAX_CHUNKED_UPLOAD_BYTES:
            raise ServiceError(ErrorCode.UPLOAD_TOO_LARGE)
        with self._state.account_settings_lock, self._state.persistence_guard():
            receipt = self._state.account_features.get(actor, {}).get(
                UPLOAD_RECEIPTS_FEATURE, {},
            ).get(request_id)
            if receipt is not None:
                if (receipt["id"] != normalized.id or "photo_ids" not in receipt
                        or ("group_ids" in receipt) != grouped):
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT,
                                       "This upload key belongs to another save.")
                if grouped:
                    self._photo_group_receipt_ids(receipt, len(parts))
            else:
                _, _, _, current = self._update_context(actor, normalized)
                self._require_append_capacity(current["messages"] if current else [], len(parts))
        return normalized, tuple(parts)

    def complete_photo_batch_upload(
        self, actor: str, request: QuickReplyRequestPayload, request_id: str,
        parts: tuple[PhotoBatchPart, ...], contents: bytes,
    ) -> dict:
        return self._complete_photo_batch_upload(actor, request, request_id, parts, contents, grouped=False)

    def complete_photo_album_upload(
        self, actor: str, request: QuickReplyRequestPayload, request_id: str,
        parts: tuple[PhotoBatchPart, ...], contents: bytes,
    ) -> dict:
        return self._complete_photo_batch_upload(actor, request, request_id, parts, contents, grouped=True)

    def _complete_photo_batch_upload(
        self, actor: str, request: QuickReplyRequestPayload, request_id: str,
        parts: tuple[PhotoBatchPart, ...], contents: bytes, *, grouped: bool,
    ) -> dict:
        normalized = self._media_upload_request(request, request_id)
        if not 2 <= len(parts) <= 20 or sum(part.size_bytes for part in parts) != len(contents):
            raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
        photos = []
        manifest = []
        offset = 0
        for part in parts:
            body = contents[offset:offset + part.size_bytes]
            offset += part.size_bytes
            photos.append((part, body))
            manifest.append({
                "filename": part.filename, "size_bytes": part.size_bytes,
                "text": part.text, "formatting": part.formatting,
                "sha256": hashlib.sha256(body).hexdigest(),
            })
        identity = {"kind": "photo_album" if grouped else "photo_batch", "id": normalized.id,
                    "operation": normalized.operation, "revision": normalized.revision,
                    "name": normalized.name, "photos": manifest}
        fingerprint = hashlib.sha256(json.dumps(
            identity, ensure_ascii=False, sort_keys=True, separators=(",", ":"),
        ).encode("utf-8")).hexdigest()
        with (self._state.gif_libraries_lock, self._state.sticker_libraries_lock,
              self._mutation_guard()):
            receipt = self._state.account_features.get(actor, {}).get(
                UPLOAD_RECEIPTS_FEATURE, {},
            ).get(request_id)
            replayed = receipt is not None
            if receipt is not None:
                if (receipt["fingerprint"] != fingerprint or "photo_ids" not in receipt
                        or ("group_ids" in receipt) != grouped):
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT,
                                       "This upload key has different content.")
                reply = self.get(actor, normalized.id)
            else:
                reply = self._update_locked(actor, normalized, photo_batch=PhotoBatchUploadCommit(
                    tuple(photos), request_id, fingerprint, grouped,
                ))
                receipt = self._state.account_features[actor][UPLOAD_RECEIPTS_FEATURE][request_id]
            result = {**reply, "upload_request_id": request_id,
                      "uploaded_photo_ids": list(receipt["photo_ids"]), "replayed": replayed}
            if grouped:
                result["uploaded_group_ids"] = self._photo_group_receipt_ids(receipt, len(parts))
            return result

    @staticmethod
    def _photo_group_receipt_ids(receipt: dict, count: int) -> list[str]:
        identifiers = receipt.get("group_ids")
        expected = count // MEDIA_GROUP_MAX_ITEMS + int(count % MEDIA_GROUP_MAX_ITEMS >= 2)
        if (not isinstance(identifiers, list) or len(identifiers) != expected
                or any(not optional_media_group_id(identifier) for identifier in identifiers)
                or len(set(identifiers)) != len(identifiers)):
            raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "The photo group receipt is unavailable.")
        return list(identifiers)

    @staticmethod
    def _descriptor(identifier: str, reply: dict, premium: bool) -> dict:
        photo_group_sizes(reply["messages"])
        return {"id": identifier, "name": reply["name"], "revision": reply["revision"],
                "messages": reply["messages"], "premium": premium, "deleted": reply.get("deleted", False)}

    @staticmethod
    def _name(value: object) -> str:
        if isinstance(value, str):
            name = value.strip()
            if 0 < len(name) <= 32 and all(
                ord(char) <= 0xFFFF and (
                    unicodedata.category(char)[0] in "LN" or char in "_\u200c\u00b7"
                    or 0x0D80 <= ord(char) <= 0x0DFF)
                for char in name
            ):
                return name
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a valid shortcut name of up to 32 characters.")

    @staticmethod
    def _require_append_capacity(current: list[dict], count: int = 1) -> None:
        if len(current) + count > 20:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "A shortcut can contain up to 20 messages.")

    def _edit_messages(self, actor: str, current: list[dict], request: QuickReplyRequestPayload,
                       media_upload: MediaUploadCommit | None = None) -> tuple[list[dict], dict | None]:
        operation = request.operation
        if operation not in ("append", "edit", "remove", "remove_many"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut operation.")
        if operation in ("remove", "remove_many"):
            ids = [request.message_id] if operation == "remove" else request.message_ids
            if (not isinstance(ids, list) or not 0 < len(ids) <= 20
                    or any(not isinstance(identifier, str) or len(identifier) > 64 for identifier in ids)):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut message selection.")
            selected = set(ids)
            if not selected.issubset(item["id"] for item in current):
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND, "Shortcut message not found.")
            return [item for item in current if item["id"] not in selected], None

        messages = list(current)
        if operation == "append":
            self._require_append_capacity(messages)
            index = len(messages)
            identifier = uuid4().hex
        else:
            identifier = request.message_id
            index = next((i for i, item in enumerate(messages) if item["id"] == identifier), None)
            if index is None:
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND, "Shortcut message not found.")
        group_id = "" if operation == "append" else messages[index].get("grouped_id", "")
        if group_id and request.photo_id != messages[index].get("photo", {}).get("id"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                               "A grouped photo can change its caption; remove it to replace the media.")
        message, prepared_media = self._message(actor, request, identifier, media_upload)
        if group_id:
            message["grouped_id"] = group_id
        if operation == "append":
            messages.append(message)
        else:
            messages[index] = message
        if len(json.dumps(messages, ensure_ascii=False).encode("utf-8")) > 256_000:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "The shortcut is too large.")
        return messages, prepared_media

    @staticmethod
    def _caption(request: QuickReplyRequestPayload) -> dict:
        return normalize_rich_text(
            request.text, {} if request.formatting is None else request.formatting,
            max_units=1024, max_entries=256, code=ErrorCode.INVALID_INPUT_PAYLOAD,
            error="Invalid media caption formatting.",
        )

    def _message(self, actor: str, request: QuickReplyRequestPayload, identifier: str,
                 media_upload: MediaUploadCommit | None = None) -> tuple[dict, dict | None]:
        text = request.text
        media_ids = (request.sticker_id, request.gif_id, request.photo_id, request.file_id,
                     request.voice_id, request.video_note_id)
        if (any(not isinstance(value, str) for value in media_ids)
                or sum(bool(value) for value in media_ids) + (media_upload is not None) > 1):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose one valid media item.")
        if request.sticker_id:
            if text != "" or request.formatting not in (None, {}, {"spans": [], "blocks": []}):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Stickers cannot have a caption.")
            sticker = self._stickers.resolve_item(actor, request.sticker_id)
            if sticker["document_media"]["sticker"]["set_kind"] != "regular":
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a regular sticker.")
            return ({"id": identifier, "text": "", "formatting": {"spans": [], "blocks": []},
                     "sticker": sticker}, None)
        if (request.gif_id or request.photo_id or request.file_id or request.voice_id
                or request.video_note_id or media_upload is not None):
            formatting = self._caption(request)
            kind = media_upload.kind if media_upload else next(
                kind for kind in ("gif", "photo", "file", "voice", "video_note") if getattr(request, kind + "_id")
            )
            if kind in ("voice", "video_note") and (text or formatting != {"spans": [], "blocks": []}):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Recordings cannot have a caption.")
            if media_upload is not None:
                item, prepared_media = self._media.prepare_uploaded_attachment(
                    kind, media_upload.filename, media_upload.mime_type, media_upload.contents,
                )
            elif request.voice_id:
                item, prepared_media = self._media.prepare_voice(actor, request.voice_id)
            elif request.video_note_id:
                item, prepared_media = self._media.prepare_video_note(actor, request.video_note_id)
            elif request.file_id:
                item, prepared_media = self._media.prepare_file(actor, request.file_id)
            elif request.photo_id:
                item, prepared_media = self._media.prepare_photo(actor, request.photo_id)
            else:
                item, prepared_media = self._media.prepare(actor, request.gif_id)
            return ({"id": identifier, "text": text, "formatting": formatting, kind: item}, prepared_media)
        if not isinstance(text, str) or not text.strip():
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a message.")
        formatting = normalize_rich_text(
            text, {} if request.formatting is None else request.formatting,
            max_units=4096, max_entries=256, code=ErrorCode.INVALID_INPUT_PAYLOAD,
            error="Invalid shortcut message formatting.",
        )
        return {"id": identifier, "text": text, "formatting": formatting}, None
