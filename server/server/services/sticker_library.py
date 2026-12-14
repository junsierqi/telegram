from __future__ import annotations

import base64
from collections.abc import Callable
from contextlib import nullcontext
from copy import deepcopy
import hashlib
import json
import logging
import re
import time
from uuid import uuid4

from ..protocol import AttachmentFetchResponsePayload, ErrorCode, ServiceError
from ..state import InMemoryState
from ..sticker_library import (
    StickerAssetRecord, StickerCatalogRecord, StickerLibraryRecord, StickerSetRecord,
    account_sticker_ids, active_status_document_id, prune_sticker_assets,
    quick_reply_sticker_ids, status_recent_entries, status_recent_sticker_ids, status_sticker_ids,
)
from .attachment_store import AttachmentBlobStore
from .chat import ChatService
from .document_media import validate_document_media


MAX_FAVORITES = 200
MAX_RECENT = 40
MAX_INSTALLED = 50
MAX_PACK_ITEMS = 120
MAX_STICKER_BYTES = 2 * 1024 * 1024
MAX_REVISION = (1 << 53) - 1
PACK_PAGE_SIZE = 20
ASSET_PREFIX = "sticker_asset_"
_SHORT_NAME = re.compile(r"[a-z][a-z0-9_]{2,63}\Z")


class StickerLibraryService:
    """Service-owned public packs and private account selection state."""

    def __init__(self, state: InMemoryState, blobs: AttachmentBlobStore, chat: ChatService,
                 *, clock: Callable[[], float] = time.time) -> None:
        self._state = state
        self._blobs = blobs
        self._chat = chat
        self._clock = clock

    def _library(self, actor: str) -> StickerLibraryRecord:
        if actor not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        return self._state.sticker_libraries.get(actor, StickerLibraryRecord())

    def _scope(self, actor: str, set_kind: str = "regular") -> str:
        scope = f"sticker-library:{actor}:{self._state.sticker_catalog.revision}"
        if set_kind == "regular":
            return scope
        scope += ":custom_emoji"
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            if status_sticker_ids(features):
                status = features.get("emoji_status_v2", {})
                revision = status.get("revision", 0) if isinstance(status, dict) else 0
                scope += f":status:{revision}"
        return scope

    def _check_revision(self, actor: str, scope: str, revision: int) -> StickerLibraryRecord:
        library = self._library(actor)
        if (type(revision) is not int or not 0 < revision <= MAX_REVISION
                or revision != library.revision
                or scope not in (self._scope(actor), self._scope(actor, "custom_emoji"))):
            raise ServiceError(ErrorCode.STICKER_LIBRARY_CONFLICT)
        return library

    @staticmethod
    def _valid_text(value: str, limit: int) -> bool:
        if not isinstance(value, str) or "\0" in value:
            return False
        try:
            return len(value.encode("utf-8")) <= limit
        except UnicodeEncodeError:
            return False

    @staticmethod
    def _token(value: str) -> None:
        if not value or not StickerLibraryService._valid_text(value, 512):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)

    @staticmethod
    def _item(asset: StickerAssetRecord, library: StickerLibraryRecord) -> dict:
        return {"id": asset.sticker_id, "attachment_id": asset.sticker_id,
                "filename": asset.filename, "mime_type": asset.mime_type,
                "size_bytes": asset.size_bytes, "document_media": deepcopy(asset.document_media),
                "favorite": asset.sticker_id in library.favorite_ids}

    def _can_read(self, identifier: str, library: StickerLibraryRecord) -> bool:
        return (identifier in library.favorite_ids or identifier in library.recent_ids
                or any(identifier in pack.sticker_ids for pack in self._state.sticker_catalog.sets.values()))

    def _asset(self, identifier: str, library: StickerLibraryRecord, actor: str) -> StickerAssetRecord:
        self._token(identifier)
        with self._state.account_settings_lock:
            asset = self._state.sticker_catalog.assets.get(identifier)
            if asset is None:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            owned = identifier in account_sticker_ids(self._state.account_features.get(actor, {}))
            if not (owned or self._can_read(identifier, library)
                    or self._visible_status_document(actor, identifier)):
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
        return asset

    def _visible_status_document(self, actor: str, identifier: str) -> bool:
        """Additional status grant; caller holds account_settings_lock."""
        now_ms = int(self._clock() * 1000)
        for owner, features in self._state.account_features.copy().items():
            if (owner == actor or owner not in self._state.users or not features.get("premium")
                    or active_status_document_id(features, now_ms) != identifier):
                continue
            for conversation in self._state.conversations.copy().values():
                if (conversation.effective_peer_kind != "user"
                        or actor not in conversation.participant_user_ids
                        or owner not in conversation.participant_user_ids):
                    continue
                try:
                    current = self._chat.require_message_delivery(conversation.conversation_id, actor)
                except ServiceError:
                    continue
                if (current.effective_peer_kind == "user"
                        and len(current.participant_user_ids) == 2
                        and owner in current.participant_user_ids):
                    return True
        return False

    def resolve_status_document(self, actor: str, identifier: str,
                                *, verify_bytes: bool = False) -> dict:
        """Read under account lock only, including when called by mixed legacy writes.

        Catalogue replacement/pruning also owns this lock. Never acquire the
        library lock here after a status caller has acquired the account lock.
        """
        with self._state.account_settings_lock:
            asset = self._asset(identifier, self._library(actor), actor)
            if asset.document_media.get("sticker", {}).get("set_kind") != "custom_emoji":
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a custom emoji.")
            if verify_bytes:
                self._fetch_asset(asset)
            # Status publication carries media, never the owner's favorite flag.
            return self._item(asset, StickerLibraryRecord())

    def discard_status_assets(self, keys: list[str]) -> None:
        """Status owns its commit; detached blobs may be discarded only afterward."""
        self._discard(keys)

    def resolve_item(self, actor: str, identifier: str) -> dict:
        with self._state.sticker_libraries_lock:
            library = self._library(actor)
            return self._item(self._asset(identifier, library, actor), library)

    @staticmethod
    def valid_short_name(value: str) -> bool:
        return isinstance(value, str) and bool(_SHORT_NAME.fullmatch(value.casefold()))

    def status_catalog(self, actor: str, owner: str, default_short_name: str,
                       colored_short_name: str, now_ms: int, *, generic_short_name: str = "") -> dict:
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            library = self._library(actor)
            catalog = self._state.sticker_catalog

            def items(identifiers: list[str], set_kind: str = "custom_emoji") -> list[dict]:
                return [self._item(catalog.assets[identifier], library) for identifier in identifiers
                        if identifier in catalog.assets
                        and catalog.assets[identifier].document_media["sticker"]["set_kind"] == set_kind]

            def configured(short_name: str, set_kind: str = "custom_emoji") -> list[dict]:
                if not short_name or owner not in self._state.users:
                    return []
                pack = next((value for value in catalog.sets.values()
                             if value.owner_user_id == owner and value.short_name == short_name), None)
                return items(pack.sticker_ids[:MAX_PACK_ITEMS], set_kind) if pack else []

            features = self._state.account_features.get(actor, {})
            identifier = active_status_document_id(features, now_ms)
            if features.get("emoji_status_v2", {}).get("collectible_id"):
                identifier = ""
            current = items([identifier]) if identifier else []
            return {"user_id": actor, "scope": self._scope(actor, "custom_emoji"),
                    "revision": library.revision, "colored": configured(colored_short_name),
                    "recent": items(status_recent_sticker_ids(features)),
                    "default": configured(default_short_name), "current_item": current[0] if current else None,
                    "generic_effects": configured(generic_short_name, "regular")}

    def _discard(self, keys: list[str]) -> None:
        for key in keys:
            try:
                self._blobs.discard(key)
            except OSError:
                logging.getLogger(__name__).warning("Could not remove a detached sticker blob.")

    def _commit(self, catalog: StickerCatalogRecord, libraries: dict[str, StickerLibraryRecord],
                added: list[str] | None = None, *,
                feature_updates: dict[str, dict] | None = None) -> None:
        with self._state.account_settings_lock, self._state.persistence_guard():
            old_catalog = self._state.sticker_catalog
            old_libraries = self._state.sticker_libraries
            feature_updates = feature_updates or {}
            old_features = {actor: self._state.account_features.get(actor) for actor in feature_updates}
            prospective_features = self._state.account_features | feature_updates
            detached = prune_sticker_assets(catalog, libraries, prospective_features.values())
            self._state.sticker_catalog = catalog
            self._state.sticker_libraries = libraries
            self._state.account_features.update(feature_updates)
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.sticker_catalog = old_catalog
                self._state.sticker_libraries = old_libraries
                for actor, features in old_features.items():
                    if features is None:
                        del self._state.account_features[actor]
                    else:
                        self._state.account_features[actor] = features
                self._discard(added or [])
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save your stickers. Try again.") from None
        self._discard(detached)

    def publish_set(self, actor: str, title: str, short_name: str, attachment_ids: list[str]) -> dict:
        """Explicit publication copies authorized source bytes into new public assets."""
        if (not self._valid_text(title, 512) or not title.strip() or not self.valid_short_name(short_name)
                or not isinstance(attachment_ids, list) or not 0 < len(attachment_ids) <= MAX_PACK_ITEMS
                or any(not isinstance(identifier, str) for identifier in attachment_ids)
                or len(set(attachment_ids)) != len(attachment_ids)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.sticker_libraries_lock:
            self._library(actor)
            current = self._state.sticker_catalog
            if (current.revision >= MAX_REVISION or len(current.sets) >= 1000
                    or any(pack.short_name == short_name.casefold() for pack in current.sets.values())):
                raise ServiceError(ErrorCode.STICKER_LIBRARY_CONFLICT)
            candidates = {}
            for conversation in self._state.conversations.copy().values():
                if actor not in conversation.participant_user_ids:
                    continue
                for message in list(conversation.messages):
                    if message.get("attachment_id") in attachment_ids:
                        candidates[message["attachment_id"]] = message
            catalog = deepcopy(current)
            identifier = "sticker_set_" + uuid4().hex
            pack = StickerSetRecord(identifier, title.strip(), short_name.casefold(), actor, [])
            added = []
            set_kind = None
            try:
                for source_id in attachment_ids:
                    source = candidates.get(source_id)
                    if not source:
                        raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
                    fetched = self._chat.fetch_attachment(attachment_id=source_id, requester_user_id=actor)
                    document = validate_document_media(source.get("document_media"), fetched.mime_type)
                    kind = document.get("sticker", {}).get("set_kind")
                    if (document["kind"] != "sticker" or kind not in ("regular", "custom_emoji")
                            or (set_kind is not None and kind != set_kind)):
                        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                    set_kind = kind
                    contents = base64.b64decode(fetched.content_b64, validate=True)
                    if not contents or len(contents) > MAX_STICKER_BYTES:
                        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                    asset_id = ASSET_PREFIX + uuid4().hex
                    key = self._blobs.put(asset_id, contents)
                    if key:
                        added.append(key)
                    document["sticker"]["set_id"] = identifier
                    catalog.assets[asset_id] = StickerAssetRecord(
                        asset_id, fetched.filename, fetched.mime_type, len(contents), document,
                        hashlib.sha256(contents).hexdigest(), "" if key else fetched.content_b64, key,
                    )
                    pack.sticker_ids.append(asset_id)
            except ServiceError:
                self._discard(added)
                raise
            except (OSError, ValueError):
                self._discard(added)
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from None
            catalog.sets[identifier] = pack
            catalog.revision += 1
            self._commit(catalog, dict(self._state.sticker_libraries), added)
            return {"set_id": identifier, "short_name": pack.short_name, "revision": pack.revision}

    def withdraw_set(self, actor: str, identifier: str, revision: int) -> dict:
        self._token(identifier)
        with self._state.sticker_libraries_lock:
            self._library(actor)
            current = self._state.sticker_catalog
            pack = current.sets.get(identifier)
            if not pack or pack.owner_user_id != actor:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if (type(revision) is not int or revision != pack.revision
                    or current.revision >= MAX_REVISION):
                raise ServiceError(ErrorCode.STICKER_LIBRARY_CONFLICT)
            catalog = deepcopy(current)
            catalog.sets.pop(identifier)
            catalog.revision += 1
            libraries = deepcopy(self._state.sticker_libraries)
            for library in libraries.values():
                if identifier in library.installed_set_ids:
                    if library.revision >= MAX_REVISION:
                        raise ServiceError(ErrorCode.STICKER_LIBRARY_CONFLICT)
                    library.installed_set_ids.remove(identifier)
                    library.revision += 1
            self._commit(catalog, libraries)
            return {"set_id": identifier, "removed": True}

    def item(self, actor: str, scope: str, revision: int, identifier: str) -> dict:
        with self._state.sticker_libraries_lock:
            library = self._check_revision(actor, scope, revision)
            return self._item(self._asset(identifier, library, actor), library)

    def update(self, actor: str, scope: str, revision: int, identifier: str,
               operation: str, enabled: bool) -> dict:
        self._token(identifier)
        if type(enabled) is not bool or operation not in ("favorite", "remove_recent", "install", "record_recent"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.sticker_libraries_lock, (
            self._state.account_settings_lock if operation == "remove_recent" else nullcontext()
        ):
            current = self._check_revision(actor, scope, revision)
            library = deepcopy(current)
            asset = None
            if operation == "install":
                if enabled and identifier not in self._state.sticker_catalog.sets:
                    raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
                selected = library.installed_set_ids
                limit = MAX_INSTALLED
            else:
                asset = self._asset(identifier, current, actor)
                selected = library.favorite_ids if operation == "favorite" else library.recent_ids
                limit = MAX_FAVORITES if operation == "favorite" else MAX_RECENT
            if operation == "record_recent":
                if identifier in selected:
                    selected.remove(identifier)
                selected.insert(0, identifier)
                del selected[MAX_RECENT:]
            else:
                if operation == "remove_recent":
                    enabled = False
                if enabled and identifier not in selected:
                    if len(selected) >= limit:
                        raise ServiceError(ErrorCode.STICKER_LIBRARY_LIMIT)
                    selected.insert(0, identifier)
                elif not enabled and identifier in selected:
                    selected.remove(identifier)
            feature_updates = {}
            if (operation == "remove_recent" and asset is not None
                    and asset.document_media["sticker"]["set_kind"] == "custom_emoji"
                    and scope == self._scope(actor, "custom_emoji")):
                previous = self._state.account_features.get(actor, {})
                recent = status_recent_sticker_ids(previous)
                if identifier in recent:
                    features = dict(previous)
                    features["emoji_status_recent"] = [item for item in recent if item != identifier]
                    if "emoji_status_recent_typed" in features:
                        features["emoji_status_recent_typed"] = [
                            item for item in status_recent_entries(previous)
                            if item != {"document_id": identifier}
                        ]
                    feature_updates[actor] = features
            changed = library != current or bool(feature_updates)
            if changed:
                if revision == MAX_REVISION:
                    raise ServiceError(ErrorCode.STICKER_LIBRARY_CONFLICT)
                library.revision += 1
                libraries = dict(self._state.sticker_libraries)
                libraries[actor] = library
                self._commit(deepcopy(self._state.sticker_catalog), libraries,
                             feature_updates=feature_updates)
            return {"user_id": actor, "scope": scope, "revision": library.revision, "changed": changed}

    def query(
        self, actor: str, query: str = "", set_id: str = "", offset: str = "",
        set_kind: str = "regular",
    ) -> dict:
        if (not self._valid_text(query, 4096) or not self._valid_text(set_id, 512)
                or not isinstance(offset, str) or len(offset) > 4096 or (query and set_id)
                or set_kind not in ("regular", "custom_emoji")):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        query = query.strip().casefold()
        with self._state.sticker_libraries_lock, (
            self._state.account_settings_lock if set_kind == "custom_emoji" else nullcontext()
        ):
            library = self._library(actor)
            catalog = self._state.sticker_catalog
            scope = self._scope(actor, set_kind)
            after = ""
            if offset:
                try:
                    cursor = json.loads(base64.b64decode(offset, altchars=b"-_", validate=True))
                    if (not isinstance(cursor, dict) or cursor.get("scope") != scope
                            or cursor.get("query") != query or cursor.get("set_id") != set_id
                            or type(cursor.get("revision")) is not int or cursor["revision"] != library.revision
                            or not isinstance(cursor.get("after"), str)):
                        raise ValueError("stale sticker cursor")
                    after = cursor["after"]
                except (ValueError, KeyError, TypeError):
                    raise ServiceError(ErrorCode.STICKER_LIBRARY_CONFLICT) from None
            def items(identifiers: list[str], all_items: bool = False) -> list[dict]:
                return [self._item(catalog.assets[identifier], library) for identifier in identifiers
                        if identifier in catalog.assets
                        and catalog.assets[identifier].document_media["sticker"]["set_kind"] == set_kind
                        and (all_items or not query or query in (
                            catalog.assets[identifier].filename + " "
                            + catalog.assets[identifier].document_media["sticker"]["alt"]).casefold())]
            groups = []
            if not set_id and not after:
                recent = library.recent_ids
                if set_kind == "custom_emoji":
                    recent = list(dict.fromkeys([
                        *status_recent_sticker_ids(self._state.account_features.get(actor, {})),
                        *recent,
                    ]))
                for kind, title, identifiers in (
                    ("favorites", "Favorite emoji" if set_kind == "custom_emoji"
                     else "Favorite stickers", library.favorite_ids),
                    ("recent", "Recent emoji" if set_kind == "custom_emoji"
                     else "Recent stickers", recent),
                ):
                    selected = items(identifiers)
                    if selected:
                        groups.append({"kind": kind, "id": "", "title": title,
                                       "installed": False, "items": selected})
            packs = []
            for identifier, pack in sorted(catalog.sets.items()):
                if identifier <= after or (set_id and set_id not in (identifier, pack.short_name)):
                    continue
                if not query and not set_id and identifier not in library.installed_set_ids:
                    continue
                matches = items(pack.sticker_ids, not query or query in pack.title.casefold())
                if not matches:
                    continue
                packs.append({"kind": "pack", "id": identifier, "title": pack.title,
                              "installed": identifier in library.installed_set_ids, "items": matches})
            next_offset = ""
            if len(packs) > PACK_PAGE_SIZE:
                cursor = {"scope": scope, "revision": library.revision, "query": query,
                          "set_id": set_id, "after": packs[PACK_PAGE_SIZE - 1]["id"]}
                next_offset = base64.urlsafe_b64encode(json.dumps(cursor).encode()).decode()
            groups.extend(packs[:PACK_PAGE_SIZE])
            return {"user_id": actor, "scope": scope, "revision": library.revision,
                    "groups": groups, "next_offset": next_offset}

    def fetch(self, actor: str, attachment_id: str) -> AttachmentFetchResponsePayload | None:
        if not isinstance(attachment_id, str):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if not attachment_id.startswith(ASSET_PREFIX):
            return None
        with self._state.sticker_libraries_lock:
            asset = self._asset(attachment_id, self._library(actor), actor)
            return self._fetch_asset(asset)

    def fetch_template(self, actor: str, attachment_id: str) -> AttachmentFetchResponsePayload:
        """Read an owned template without acquiring the catalogue lock after chat.

        Catalogue replacement/pruning and lifecycle commits hold persistence;
        normal account mutations also hold the account lock. Keep both through
        the read, including the standalone lifecycle persistence-guard fallback.
        Public/Favorite/Recent grants do not authorize this narrower operation.
        """
        self._token(attachment_id)
        with self._state.account_settings_lock, self._state.persistence_guard():
            if attachment_id not in quick_reply_sticker_ids(self._state.account_features.get(actor, {})):
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            asset = self._state.sticker_catalog.assets.get(attachment_id)
            if asset is None:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
            return self._fetch_asset(asset)

    def _fetch_asset(self, asset: StickerAssetRecord) -> AttachmentFetchResponsePayload:
        try:
            contents = self._blobs.get_verified(
                asset.storage_key, asset.content_b64, asset.size_bytes, asset.sha256,
            )
        except (OSError, ValueError):
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT) from None
        return AttachmentFetchResponsePayload(
            attachment_id=asset.sticker_id, conversation_id="", uploader_user_id="",
            filename=asset.filename, mime_type=asset.mime_type, size_bytes=asset.size_bytes,
            content_b64=base64.b64encode(contents).decode("ascii"),
        )
