from __future__ import annotations

import base64
import hashlib
import logging
from collections.abc import Callable, Iterable
from copy import deepcopy
from uuid import uuid4

from ..protocol import AttachmentFetchResponsePayload, ErrorCode, ServiceError
from ..state import InMemoryState
from .attachment_store import AttachmentBlobStore


MEDIA_PREFIX = "quick_reply_media_"
MEDIA_FEATURE = "quick_reply_media"


def quick_reply_media_ids(features: dict) -> set[str]:
    return {
        message["gif"]["attachment_id"]
        for reply in features.get("quick_replies", {}).values()
        for message in reply.get("messages", ())
        if isinstance(message.get("gif"), dict)
        and isinstance(message["gif"].get("attachment_id"), str)
    }


def quick_reply_media_metadata(features: dict) -> list[dict]:
    assets = features.get(MEDIA_FEATURE, {})
    return [
        {"id": identifier, **{
            key: deepcopy(assets[identifier][key])
            for key in ("filename", "mime_type", "size_bytes", "sha256", "document_media")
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

    def publish(self, asset: dict) -> dict:
        # Preparation has no filesystem side effect; publish is inside the final
        # guarded feature transaction, after normalization/limits have passed.
        try:
            contents = base64.b64decode(asset["content_b64"], validate=True)
            key = self._blobs.put(asset["id"], contents)
        except (OSError, ValueError):
            self.discard([{"storage_key": asset["id"] + ".bin"}])
            raise ServiceError(ErrorCode.UNKNOWN, "The template GIF could not be stored.") from None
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
