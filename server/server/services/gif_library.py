from __future__ import annotations

import base64
import hashlib
import json
import logging
import time
from collections.abc import Callable
from contextlib import nullcontext
from dataclasses import asdict
from uuid import uuid4

from ..media_library import GifLibraryRecord, SavedGifRecord
from ..protocol import (
    AttachmentFetchResponsePayload,
    ErrorCode,
    GifCatalogResponsePayload,
    GifItemPayload,
    GifLibraryUpdateResponsePayload,
    ServiceError,
)
from ..state import InMemoryState
from .attachment_store import AttachmentBlobStore
from .chat import ChatService


MAX_SAVED_GIFS = 200
MAX_GIF_BYTES = 8 * 1024 * 1024
MAX_WIRE_REVISION = (1 << 53) - 1
SEARCH_PAGE_SIZE = 30
SAVED_GIF_PREFIX = "saved_gif_"


class GifLibraryService:
    """Account-owned copies survive source-message removal without widening its ACL."""

    def __init__(self, state: InMemoryState, blobs: AttachmentBlobStore, chat: ChatService,
                 *, clock: Callable[[], float] = time.time,
                 template_item: Callable[[str, str], GifItemPayload | None] | None = None,
                 template_fetch: Callable[[str, str], AttachmentFetchResponsePayload | None] | None = None) -> None:
        self._state = state
        self._blobs = blobs
        self._chat = chat
        self._clock = clock
        self._template_item = template_item
        self._template_fetch = template_fetch

    @staticmethod
    def _scope(user_id: str) -> str:
        return "gif-library:" + user_id

    def _library(self, user_id: str) -> GifLibraryRecord:
        if user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        return self._state.gif_libraries.get(user_id, GifLibraryRecord())

    def _check_revision(self, user_id: str, scope: str, revision: int) -> GifLibraryRecord:
        current = self._library(user_id)
        if (type(revision) is not int or not 0 < revision <= MAX_WIRE_REVISION
                or not isinstance(scope, str) or scope != self._scope(user_id)
                or revision != current.revision):
            raise ServiceError(ErrorCode.GIF_LIBRARY_CONFLICT)
        return current

    @staticmethod
    def _check_id(gif_id: str) -> None:
        if not isinstance(gif_id, str) or not 0 < len(gif_id) <= 512 or "\0" in gif_id:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)

    @staticmethod
    def _saved_item(record: SavedGifRecord) -> GifItemPayload:
        return GifItemPayload(record.gif_id, record.gif_id, record.filename, record.mime_type,
                              dict(record.document_media), True)

    def _candidates(self, user_id: str) -> dict[str, tuple[GifItemPayload, str]]:
        result = {}
        now = int(self._clock() * 1000)
        for conversation in self._state.conversations.copy().values():
            if user_id not in conversation.participant_user_ids:
                continue
            hidden = self._chat.hidden_message_ids(conversation.conversation_id, user_id)
            for message in list(conversation.messages):
                attachment_id = message.get("attachment_id", "")
                attachment = self._state.attachments.get(attachment_id)
                if (not attachment or message.get("deleted") or message.get("message_id") in hidden
                        or (message.get("scheduled") and message.get("sender_user_id") != user_id)
                        or (message.get("expires_at_ms", 0) and message["expires_at_ms"] <= now)
                        or attachment.mime_type not in ("image/gif", "video/mp4")):
                    continue
                document = message.get("document_media") or {}
                if not isinstance(document, dict):
                    continue
                if document.get("kind") in ("file", "sticker"):
                    continue
                if document.get("kind") != "animation" and attachment.mime_type != "image/gif":
                    continue
                attributes = {"kind": "animation", "width": document.get("width", 0),
                              "height": document.get("height", 0), "duration_ms": document.get("duration_ms", 0)}
                if (any(type(attributes[key]) is not int or attributes[key] < 0
                        for key in ("width", "height", "duration_ms"))
                        or bool(attributes["width"]) != bool(attributes["height"])
                        or attributes["width"] * attributes["height"] > 64 * 1024 * 1024
                        or attributes["duration_ms"] > MAX_WIRE_REVISION):
                    continue
                filename = message.get("filename") or attachment.filename or "animation.gif"
                if not isinstance(filename, str) or len(filename) > 1024 or "\0" in filename:
                    continue
                result[attachment_id] = (
                    GifItemPayload(attachment_id, attachment_id, filename, attachment.mime_type, attributes, False),
                    str(message.get("text", "")),
                )
        return result

    @staticmethod
    def _query_hash(query: str) -> str:
        return hashlib.sha256(query.encode("utf-8")).hexdigest()

    def query(self, user_id: str, query: str = "", offset: str = "") -> GifCatalogResponsePayload:
        if (not isinstance(query, str) or len(query) > 4096 or "\0" in query
                or not isinstance(offset, str) or len(offset) > 4096):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        try:
            if len(query.encode("utf-8")) > 4096:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        except UnicodeEncodeError:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD) from None
        query = query.strip().casefold()
        with self._state.gif_libraries_lock:
            library = self._library(user_id)
            if not query:
                if offset:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                return GifCatalogResponsePayload(user_id, self._scope(user_id), library.revision,
                                                 [self._saved_item(item) for item in library.items])
            after = ""
            if offset:
                try:
                    cursor = json.loads(base64.b64decode(offset, altchars=b"-_", validate=True))
                    if (not isinstance(cursor, dict) or cursor.get("owner") != user_id
                            or cursor.get("query") != self._query_hash(query)
                            or type(cursor.get("revision")) is not int
                            or cursor["revision"] != library.revision):
                        raise ValueError("cursor context changed")
                    after = cursor["after"]
                    self._check_id(after)
                except (ValueError, KeyError, TypeError, ServiceError):
                    raise ServiceError(ErrorCode.GIF_LIBRARY_CONFLICT) from None
            saved = {item.source_attachment_id: item for item in library.items}
            matches = {
                item.gif_id: self._saved_item(item) for item in library.items
                if query in (item.filename + " " + item.caption).casefold()
            }
            for source_id, (item, caption) in self._candidates(user_id).items():
                if query not in (item.filename + " " + caption).casefold():
                    continue
                selected = self._saved_item(saved[source_id]) if source_id in saved else item
                matches[selected.id] = selected
            remaining = [matches[key] for key in sorted(matches) if key > after]
            page = remaining[:SEARCH_PAGE_SIZE]
            next_offset = ""
            if len(remaining) > len(page):
                value = {"owner": user_id, "query": self._query_hash(query),
                         "revision": library.revision, "after": page[-1].id}
                next_offset = base64.urlsafe_b64encode(json.dumps(value).encode()).decode()
            return GifCatalogResponsePayload(user_id, self._scope(user_id), library.revision, page, next_offset)

    def item(self, user_id: str, scope: str, revision: int, gif_id: str) -> GifCatalogResponsePayload:
        self._check_id(gif_id)
        with self._state.gif_libraries_lock:
            library = self._check_revision(user_id, scope, revision)
            item = self._resolve_item(user_id, gif_id, library)
            return GifCatalogResponsePayload(user_id, scope, revision, [item])

    def _resolve_item(self, user_id: str, gif_id: str, library: GifLibraryRecord) -> GifItemPayload:
        saved = next((item for item in library.items if item.gif_id == gif_id), None)
        if saved:
            return self._saved_item(saved)
        candidate = self._candidates(user_id).get(gif_id)
        if candidate:
            return candidate[0]
        if self._template_item:
            item = self._template_item(user_id, gif_id)
            if item is not None:
                return item
        raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)

    def _source_body(self, user_id: str, item: GifItemPayload) -> tuple[AttachmentFetchResponsePayload, bytes]:
        try:
            fetched = self.fetch(user_id, item.attachment_id)
            if fetched is None and self._template_fetch:
                fetched = self._template_fetch(user_id, item.attachment_id)
            if fetched is None:
                fetched = self._chat.fetch_attachment(
                    attachment_id=item.attachment_id, requester_user_id=user_id,
                )
            contents = base64.b64decode(fetched.content_b64, validate=True)
        except (OSError, ValueError):
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT) from None
        if (fetched.attachment_id != item.attachment_id or not contents
                or len(contents) > MAX_GIF_BYTES or len(contents) != fetched.size_bytes
                or fetched.mime_type != item.mime_type):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        return fetched, contents

    def source_for_template(self, user_id: str, gif_id: str) -> tuple[dict, bytes]:
        """Detach an authorized source before the template creates its own asset.

        Keep the existing lifecycle order: GIF library before message guards.
        The eventual automatic reply reads the independent template asset and
        never enters this catalogue/source path while holding chat locks.
        """
        self._check_id(gif_id)
        with self._state.gif_libraries_lock, self._chat.message_mutation():
            item = self._resolve_item(user_id, gif_id, self._library(user_id))
            _, contents = self._source_body(user_id, item)
            return asdict(item), contents

    def set_saved(self, user_id: str, scope: str, revision: int,
                  gif_id: str, enabled: bool) -> GifLibraryUpdateResponsePayload:
        self._check_id(gif_id)
        if type(enabled) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        # Only copying reads a message/template source. Unsave callers may
        # already own account_settings_lock; acquiring message locks there
        # would invert the existing automatic-reply/catalogue withdrawal order.
        with self._state.gif_libraries_lock, (
            self._chat.message_mutation() if enabled else nullcontext()
        ):
            current = self._check_revision(user_id, scope, revision)
            selected = next((item for item in current.items
                             if gif_id in (item.gif_id, item.source_attachment_id)), None)
            if bool(selected) == enabled:
                return GifLibraryUpdateResponsePayload(user_id, scope, revision, enabled, False)
            if revision == MAX_WIRE_REVISION:
                raise ServiceError(ErrorCode.GIF_LIBRARY_CONFLICT)
            added = None
            if enabled:
                if len(current.items) >= MAX_SAVED_GIFS:
                    raise ServiceError(ErrorCode.GIF_LIBRARY_LIMIT)
                candidate = self._candidates(user_id).get(gif_id)
                item, caption = candidate if candidate else (
                    self._resolve_item(user_id, gif_id, current), "",
                )
                fetched, contents = self._source_body(user_id, item)
                identifier = SAVED_GIF_PREFIX + uuid4().hex
                try:
                    key = self._blobs.put(identifier, contents)
                except OSError:
                    raise ServiceError(ErrorCode.UNKNOWN, "Could not store this GIF. Try again.") from None
                added = SavedGifRecord(identifier, item.attachment_id, item.filename, item.mime_type,
                                       len(contents), dict(item.document_media), int(self._clock() * 1000),
                                       hashlib.sha256(contents).hexdigest(), caption,
                                       "" if key else fetched.content_b64, key)
                items = [added, *current.items]
            else:
                items = [item for item in current.items if item is not selected]
            previous = self._state.gif_libraries.get(user_id)
            updated = GifLibraryRecord(revision + 1, items)
            self._state.gif_libraries[user_id] = updated
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.gif_libraries.pop(user_id, None)
                else:
                    self._state.gif_libraries[user_id] = previous
                if added:
                    self._discard(added.storage_key)
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your GIF library. Try again.") from None
            if selected:
                self._discard(selected.storage_key)
            return GifLibraryUpdateResponsePayload(user_id, scope, updated.revision, enabled, True)

    def _discard(self, key: str) -> None:
        try:
            self._blobs.discard(key)
        except OSError:
            logging.getLogger(__name__).warning("Could not remove a detached saved GIF blob.")

    def fetch(self, user_id: str, attachment_id: str) -> AttachmentFetchResponsePayload | None:
        if not isinstance(attachment_id, str):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not attachment_id.startswith(SAVED_GIF_PREFIX):
            return None
        with self._state.gif_libraries_lock:
            record = next((item for item in self._library(user_id).items if item.gif_id == attachment_id), None)
            if not record:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            try:
                contents = self._blobs.get_verified(
                    record.storage_key, record.content_b64, record.size_bytes, record.sha256,
                )
            except (OSError, ValueError):
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT) from None
            return AttachmentFetchResponsePayload(
                attachment_id=record.gif_id, conversation_id="", uploader_user_id=user_id,
                filename=record.filename, mime_type=record.mime_type, size_bytes=record.size_bytes,
                content_b64=base64.b64encode(contents).decode("ascii"),
            )
