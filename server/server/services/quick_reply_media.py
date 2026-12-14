from __future__ import annotations

import base64
import hashlib
import logging
import re
from collections.abc import Callable, Iterable
from copy import deepcopy
from uuid import uuid4

from ..protocol import (
    MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES, AttachmentFetchChunkResponsePayload,
    AttachmentFetchResponsePayload, ErrorCode, GifItemPayload, ServiceError,
)
from ..state import InMemoryState
from .attachment_store import AttachmentBlobStore
from .attachment_uploads import MAX_CHUNKED_UPLOAD_BYTES
from .image_metadata import png_dimensions
from .document_media import MAX_VIDEO_NOTE_BYTES, video_note_document_from_mp4, voice_document_from_wav


MEDIA_PREFIX = "quick_reply_media_"
MEDIA_FEATURE = "quick_reply_media"
MAX_PHOTO_BYTES = 8 * 1024 * 1024
MAX_PHOTO_SIDE = 4096


def quick_reply_media_ids(features: dict) -> set[str]:
    return {
        message[media_key]["attachment_id"]
        for reply in features.get("quick_replies", {}).values()
        for message in reply.get("messages", ())
        for media_key in ("gif", "photo", "file", "voice", "video_note")
        if isinstance(message.get(media_key), dict)
        and isinstance(message[media_key].get("attachment_id"), str)
    }


def quick_reply_media_metadata(features: dict) -> list[dict]:
    assets = features.get(MEDIA_FEATURE, {})
    return [
        {"id": identifier, **{
            key: deepcopy(assets[identifier][key])
            for key in ("filename", "mime_type", "size_bytes", "sha256", "document_media",
                        "kind", "width", "height") if key in assets[identifier]
        }}
        for identifier in sorted(quick_reply_media_ids(features)) if identifier in assets
    ]


class QuickReplyMediaService:
    """Private template assets, independent of messages and Saved GIF membership."""

    def __init__(self, state: InMemoryState, blobs: AttachmentBlobStore, *,
                 source_reader: Callable[[str, str], tuple[dict, bytes]]) -> None:
        self._state = state
        self._blobs = blobs
        self._source_reader = source_reader

    @staticmethod
    def _descriptor(identifier: str, asset: dict) -> dict:
        return {
            "id": identifier, "attachment_id": identifier, "saved": False,
            "filename": asset["filename"], "mime_type": asset["mime_type"],
            "document_media": deepcopy(asset["document_media"]),
        }

    def prepare(self, actor: str, source_id: str) -> tuple[dict, dict | None]:
        # The update caller holds GIF/Sticker/message/account/persistence guards.
        if not isinstance(source_id, str) or not source_id or len(source_id) > 512 or "\0" in source_id:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid GIF.")
        if source_id.startswith(MEDIA_PREFIX):
            asset = self._owned_asset(actor, source_id)
            if asset.get("kind", "gif") != "gif":
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            self._read(asset)
            return self._descriptor(source_id, asset), None
        item, contents = self._source_reader(actor, source_id)
        identifier = MEDIA_PREFIX + uuid4().hex
        asset = {
            "id": identifier, "filename": item["filename"], "mime_type": item["mime_type"],
            "document_media": deepcopy(item["document_media"]), "size_bytes": len(contents),
            "sha256": hashlib.sha256(contents).hexdigest(),
            "content_b64": base64.b64encode(contents).decode("ascii"), "storage_key": "",
        }
        return self._descriptor(identifier, asset), asset

    @staticmethod
    def validate_photo_metadata(filename: str, mime_type: str, size_bytes: int) -> None:
        QuickReplyMediaService._validate_upload_metadata("photo", filename, mime_type, size_bytes)

    @staticmethod
    def validate_file_metadata(filename: str, mime_type: str, size_bytes: int) -> None:
        QuickReplyMediaService._validate_upload_metadata("file", filename, mime_type, size_bytes)

    @staticmethod
    def validate_voice_metadata(filename: str, mime_type: str, size_bytes: int) -> None:
        QuickReplyMediaService._validate_upload_metadata("voice", filename, mime_type, size_bytes)

    @staticmethod
    def validate_video_note_metadata(filename: str, mime_type: str, size_bytes: int) -> None:
        QuickReplyMediaService._validate_upload_metadata("video_note", filename, mime_type, size_bytes)

    @staticmethod
    def _validate_upload_metadata(kind: str, filename: str, mime_type: str, size_bytes: int) -> None:
        if (not isinstance(filename, str) or not filename.strip() or len(filename) > 255
                or any(character in filename for character in ("\0", "/", "\\"))
                or not isinstance(mime_type, str) or len(mime_type) > 255
                or not re.fullmatch(r"[A-Za-z0-9!#$%&'*+.^_`|~-]+/[A-Za-z0-9!#$%&'*+.^_`|~-]+", mime_type)
                or (kind == "photo" and mime_type != "image/png")
                or (kind == "voice" and mime_type != "audio/wav")
                or (kind == "video_note" and mime_type != "video/mp4")
                or type(size_bytes) is not int or size_bytes <= 0):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        try:
            filename.encode("utf-8")
        except UnicodeError:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from None
        maximum = (MAX_PHOTO_BYTES if kind == "photo" else MAX_VIDEO_NOTE_BYTES
                   if kind == "video_note" else MAX_CHUNKED_UPLOAD_BYTES)
        if size_bytes > maximum:
            raise ServiceError(ErrorCode.UPLOAD_TOO_LARGE)

    @staticmethod
    def _attachment_descriptor(identifier: str, asset: dict) -> dict:
        return {"id": identifier, "attachment_id": identifier, **{
            key: deepcopy(asset[key]) for key in (
                "filename", "mime_type", "size_bytes", "sha256", "width", "height", "document_media",
            ) if key in asset
        }}

    def prepare_photo(self, actor: str, identifier: str) -> tuple[dict, None]:
        return self._prepare_attachment(actor, identifier, "photo")

    def prepare_file(self, actor: str, identifier: str) -> tuple[dict, None]:
        return self._prepare_attachment(actor, identifier, "file")

    def prepare_voice(self, actor: str, identifier: str) -> tuple[dict, None]:
        return self._prepare_attachment(actor, identifier, "voice")

    def prepare_video_note(self, actor: str, identifier: str) -> tuple[dict, None]:
        return self._prepare_attachment(actor, identifier, "video_note")

    def _prepare_attachment(self, actor: str, identifier: str, kind: str) -> tuple[dict, None]:
        if (not isinstance(identifier, str) or not identifier.startswith(MEDIA_PREFIX)
                or len(identifier) > 512):
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
        asset = self._owned_asset(actor, identifier)
        if asset.get("kind") != kind:
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
        self._read(asset)
        return self._attachment_descriptor(identifier, asset), None

    def prepare_uploaded_photo(self, filename: str, contents: bytes) -> tuple[dict, dict]:
        return self.prepare_uploaded_attachment("photo", filename, "image/png", contents)

    def prepare_uploaded_attachment(self, kind: str, filename: str, mime_type: str,
                                    contents: bytes) -> tuple[dict, dict]:
        if kind not in ("photo", "file", "voice", "video_note"):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        self._validate_upload_metadata(kind, filename, mime_type, len(contents))
        identifier = MEDIA_PREFIX + uuid4().hex
        asset = {
            "id": identifier, "kind": kind, "filename": filename, "mime_type": mime_type,
            "size_bytes": len(contents), "sha256": hashlib.sha256(contents).hexdigest(),
            "content_b64": base64.b64encode(contents).decode("ascii"), "storage_key": "",
        }
        if kind == "photo":
            dimensions = png_dimensions(contents)
            if (dimensions is None or not all(0 < value <= MAX_PHOTO_SIDE for value in dimensions)
                    or max(dimensions) > 20 * min(dimensions)):
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid photo.")
            asset.update(width=dimensions[0], height=dimensions[1])
        elif kind == "voice":
            asset["document_media"] = voice_document_from_wav(contents)
        elif kind == "video_note":
            asset["document_media"] = video_note_document_from_mp4(contents)
        else:
            asset["document_media"] = {"kind": "file", "width": 0, "height": 0, "duration_ms": 0}
        return self._attachment_descriptor(identifier, asset), asset

    def publish(self, asset: dict) -> dict:
        # Preparation has no filesystem side effect; publish is inside the final
        # guarded feature transaction, after normalization/limits have passed.
        try:
            contents = base64.b64decode(asset["content_b64"], validate=True)
            key = self._blobs.put(asset["id"], contents)
        except (OSError, ValueError):
            self.discard([{"storage_key": asset["id"] + ".bin"}])
            kind = asset.get("kind", "GIF")
            raise ServiceError(ErrorCode.UNKNOWN, f"The template {kind} could not be stored.") from None
        return {**asset, "storage_key": key, "content_b64": "" if key else asset["content_b64"]}

    def discard(self, assets: Iterable[dict]) -> None:
        for asset in assets:
            try:
                self._blobs.discard(asset.get("storage_key", ""))
            except OSError:
                logging.getLogger(__name__).warning("Could not remove a detached template media blob.")

    def _owned_asset(self, actor: str, identifier: str) -> dict:
        features = self._state.account_features.get(actor, {})
        asset = features.get(MEDIA_FEATURE, {}).get(identifier)
        if not isinstance(asset, dict) or identifier not in quick_reply_media_ids(features):
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
        return asset

    def _read(self, asset: dict) -> bytes:
        try:
            return self._blobs.get_verified(
                asset["storage_key"], asset["content_b64"], asset["size_bytes"], asset["sha256"],
            )
        except (OSError, ValueError, KeyError, TypeError):
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT) from None

    def gif_item(self, actor: str, identifier: str) -> GifItemPayload | None:
        if not identifier.startswith(MEDIA_PREFIX):
            return None
        with self._state.account_settings_lock, self._state.persistence_guard():
            asset = self._owned_asset(actor, identifier)
            if asset.get("kind", "gif") != "gif":
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            return GifItemPayload(**self._descriptor(identifier, asset))

    def fetch(self, actor: str, attachment_id: str) -> AttachmentFetchResponsePayload | None:
        if not isinstance(attachment_id, str):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not attachment_id.startswith(MEDIA_PREFIX):
            return None
        # Independent owned assets need no GIF/Sticker catalogue acquisition.
        with self._state.account_settings_lock, self._state.persistence_guard():
            asset = self._owned_asset(actor, attachment_id)
            contents = self._read(asset)
            return AttachmentFetchResponsePayload(
                attachment_id=attachment_id, conversation_id="", uploader_user_id=actor,
                filename=asset["filename"], mime_type=asset["mime_type"], size_bytes=asset["size_bytes"],
                content_b64=base64.b64encode(contents).decode("ascii"),
            )

    def fetch_chunk(self, actor: str, attachment_id: str, offset_bytes: int,
                    limit_bytes: int) -> AttachmentFetchChunkResponsePayload | None:
        if (not isinstance(attachment_id, str) or not attachment_id
                or type(offset_bytes) is not int or offset_bytes < 0
                or type(limit_bytes) is not int
                or not 1 <= limit_bytes <= MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if not attachment_id.startswith(MEDIA_PREFIX):
            return None
        # A removed last reference revokes the next request, including EOF reads.
        with self._state.account_settings_lock, self._state.persistence_guard():
            asset = self._owned_asset(actor, attachment_id)
            size = asset.get("size_bytes")
            if type(size) is not int or size < 0:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            if offset_bytes > size:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            expected = min(limit_bytes, size - offset_bytes)
            try:
                contents = self._blobs.read_range(
                    key=asset["storage_key"], content_b64=asset["content_b64"],
                    size_bytes=size, offset=offset_bytes, length=expected,
                )
            except (OSError, ValueError, KeyError, TypeError):
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT) from None
            return AttachmentFetchChunkResponsePayload(
                attachment_id=attachment_id, conversation_id="", uploader_user_id=actor,
                filename=asset["filename"], mime_type=asset["mime_type"], size_bytes=size,
                offset_bytes=offset_bytes, complete=offset_bytes + expected == size,
                content_b64=base64.b64encode(contents).decode("ascii"),
            )
