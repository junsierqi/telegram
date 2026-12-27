from __future__ import annotations

from collections import Counter
from collections.abc import Iterable, Iterator
from contextlib import contextmanager

import base64
import binascii
import re
import secrets
import struct
import time
from dataclasses import replace
from typing import Callable

from ..protocol import (
    ErrorCode, ServiceError, StoryAlbumRequestPayload, StoryAlbumsReorderRequestPayload,
)
from ..state import InMemoryState, StoryRecord
from .attachment_store import AttachmentBlobStore
from .image_metadata import png_dimensions
from .story_management_receipts import StoryManagementReceiptChange, StoryManagementReceipts

_MAX_STORY_ORDER = (1 << 53) - 1
_MAX_PROFILE_PINS = 3
_ALBUM_LINK_PREFIX = "telegram-like://user/"
_ALBUM_PUBLIC_NAME = r"[a-z0-9_][a-z0-9_.-]{2,31}"
_ALBUM_NAME_PATTERN = re.compile(_ALBUM_PUBLIC_NAME, re.ASCII)
_ALBUM_LINK_PATTERN = re.compile(
    r"telegram-like://user/(" + _ALBUM_PUBLIC_NAME + r")/a/(album_[0-9a-f]{32})", re.ASCII,
)


class StoriesService:
    def __init__(self, state: InMemoryState, blobs: AttachmentBlobStore, clock: Callable[[], float] = time.time):
        self._state = state
        self._blobs = blobs
        self._clock = clock
        self._management_receipts = StoryManagementReceipts(state)

    def _feed_projection(
        self, owners: set[str], viewers: set[str],
    ) -> dict[str, frozenset[tuple[str, bool]]]:
        if not owners and not viewers:
            return {}
        with self._state.stories_lock, self._state.persistence_guard():
            owners = owners.intersection(self._state.users)
            viewers = viewers.intersection(self._state.users)
            candidates = owners | viewers | {
                viewer for viewer, contacts in self._state.contacts.items()
                if owners.intersection(contacts) and viewer in self._state.users
            }
            subscriptions = {
                viewer: set(self._state.contacts.get(viewer, ())) | {viewer}
                for viewer in candidates
            }
            wanted_owners = owners | {
                owner for viewer in viewers for owner in subscriptions[viewer]
            }
            result: dict[str, set[tuple[str, bool]]] = {viewer: set() for viewer in candidates}
            now = self._now()
            for story in self._state.stories.values():
                if story.owner_user_id not in wanted_owners or now >= story.expires_at_ms:
                    continue
                for viewer in candidates:
                    if viewer not in viewers and story.owner_user_id not in owners:
                        continue
                    if story.owner_user_id in subscriptions[viewer] and self._visible(story, viewer, now):
                        result[viewer].add((
                            story.story_id, self._is_read(story, viewer),
                        ))
            return {viewer: frozenset(rows) for viewer, rows in result.items() if rows}

    @contextmanager
    def track_feed_changes(
        self, owners: Iterable[str] = (), *, viewers: Iterable[str] = (), story_id: str = "",
    ) -> Iterator[set[str]]:
        """Collect private feed invalidations without holding locks during mutations."""
        owner_ids = {owner for owner in owners if isinstance(owner, str) and owner}
        viewer_ids = {viewer for viewer in viewers if isinstance(viewer, str) and viewer}
        if isinstance(story_id, str) and len(story_id) == 38:
            with self._state.stories_lock, self._state.persistence_guard():
                if story := self._state.stories.get(story_id):
                    owner_ids.add(story.owner_user_id)
        before = self._feed_projection(owner_ids, viewer_ids)
        changed: set[str] = set()
        yield changed
        after = self._feed_projection(owner_ids, viewer_ids)
        changed.update(
            viewer for viewer in before.keys() | after.keys()
            if before.get(viewer) != after.get(viewer)
        )

    def _now(self) -> int:
        return int(self._clock() * 1000)

    @staticmethod
    def _png(encoded: str) -> bytes:
        if not isinstance(encoded, str) or not encoded or len(encoded) > 12 * 1024 * 1024:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a PNG image of up to 8 MB.")
        try:
            image = base64.b64decode(encoded, validate=True)
        except (ValueError, binascii.Error) as error:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from error
        dimensions = png_dimensions(image)
        if not 45 <= len(image) <= 8 * 1024 * 1024 or dimensions is None:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid PNG image.")
        width, height = dimensions
        if not 0 < width <= 4096 or not 0 < height <= 4096:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a photo up to 4096 pixels on either side.")
        return image

    @staticmethod
    def _mp4(encoded: str) -> bytes:
        invalid = ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid MP4 video of up to 8 MB.")
        if not isinstance(encoded, str) or not encoded or len(encoded) > 12 * 1024 * 1024:
            raise invalid
        try:
            content = base64.b64decode(encoded, validate=True)
        except (ValueError, binascii.Error):
            raise invalid from None
        if not 32 <= len(content) <= 8 * 1024 * 1024 or content[4:8] != b"ftyp":
            raise invalid
        position, found, boxes = 0, set(), 0
        while position + 8 <= len(content):
            boxes += 1
            if boxes > 4096:
                raise invalid
            size, kind = struct.unpack_from(">I4s", content, position)
            header = 8
            if size == 1 and position + 16 <= len(content):
                size = struct.unpack_from(">Q", content, position + 8)[0]
                header = 16
            if size == 0:
                size = len(content) - position
            if size < header or (kind in (b"ftyp", b"mdat", b"moov") and size == header) or position + size > len(content):
                raise invalid
            found.add(kind)
            position += size
        if position != len(content) or not {b"ftyp", b"mdat", b"moov"}.issubset(found):
            raise invalid
        return content

    def publish(self, viewer: str, caption: str, audience: str, selected: list[str], hours: int,
                on_profile: bool, content_b64: str, mime_type: str = "image/png") -> dict:
        if (not isinstance(caption, str) or len(caption.encode("utf-16-le", errors="surrogatepass")) > 4096
                or not isinstance(audience, str) or audience not in {"public", "contacts", "selected", "only_me"}
                or type(hours) is not int or hours not in {6, 12, 24, 48} or type(on_profile) is not bool
                or not isinstance(selected, list) or len(selected) > 100
                or any(not isinstance(target, str) or target == viewer or target not in self._state.users for target in selected)
                or (audience == "selected") != bool(selected)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid story audience and expiration.")
        if mime_type == "image/png":
            contents = self._png(content_b64)
        elif mime_type == "video/mp4":
            contents = self._mp4(content_b64)
        else:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a PNG image or an MP4 video.")
        now = self._now()
        story_id = "story_" + secrets.token_hex(16)
        record = StoryRecord(story_id, viewer, caption, audience, sorted(set(selected)), now,
                             now + hours * 3600_000, on_profile, content_b64, mime_type=mime_type)
        with self._state.stories_lock:
            if viewer not in self._state.users:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            previous_order = self._state.story_source_orders.get(viewer)
            order = (previous_order or 0) + 1
            if order > _MAX_STORY_ORDER:
                raise ServiceError(ErrorCode.UNKNOWN, "The story order could not be updated.")
            record = replace(record, publication_order=order)
            try:
                key = self._blobs.put(story_id, contents)
            except OSError:
                raise ServiceError(ErrorCode.UNKNOWN, "The story media could not be saved.") from None
            if key:
                record = replace(record, storage_key=key, content_b64="")
            try:
                with self._state.persistence_guard():
                    self._state.stories[story_id] = record
                    self._state.story_source_orders[viewer] = order
                    try:
                        self._save()
                    except ServiceError:
                        del self._state.stories[story_id]
                        if previous_order is None:
                            self._state.story_source_orders.pop(viewer, None)
                        else:
                            self._state.story_source_orders[viewer] = previous_order
                        raise
            except ServiceError:
                self.discard_media(key)
                raise
            return self._descriptor(record, viewer)

    def list(self, viewer: str, owner: str, section: str, before: str) -> dict:
        if (not isinstance(owner, str) or not isinstance(section, str)
                or section not in {"active", "profile", "archive", "album_candidates"}
                or not isinstance(before, str) or len(before) > 64
                or (section != "active" and not owner)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        # Member selection includes all own Stories; Archive remains expired-only.
        if section in {"archive", "album_candidates"} and viewer != owner:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        cursor = None
        if before:
            timestamp, separator, story_id = before.partition(".")
            if not separator or not timestamp.isascii() or not timestamp.isdigit() or len(story_id) != 38:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            cursor = (int(timestamp), story_id)
        now = self._now()
        with self._state.stories_lock, self._state.account_settings_lock:
            contacts = set(self._state.contacts.get(viewer, ())) | {viewer}
            pins = self._profile_pins(owner) if section == "profile" else []
            rows = [
                story for story in self._state.stories.values()
                if (story.owner_user_id == owner if owner else story.owner_user_id in contacts)
                and (cursor is None or (story.story_id not in pins
                     and (story.created_at_ms, story.story_id) < cursor))
                and self._visible(story, viewer, now)
                and ((section == "active" and now < story.expires_at_ms)
                     or (section == "profile" and story.on_profile)
                     or (section == "archive" and now >= story.expires_at_ms)
                     or section == "album_candidates")
            ]
            rows.sort(key=lambda item: (item.created_at_ms, item.story_id), reverse=True)
            if pins and cursor is None:
                positions = {identifier: index for index, identifier in enumerate(pins)}
                rows.sort(key=lambda item: positions.get(item.story_id, len(pins)))
            page = rows[:50]
            result = {"stories": [self._descriptor(story, viewer) for story in page],
                      "next_before": f"{page[-1].created_at_ms}.{page[-1].story_id}" if len(rows) > len(page) else ""}
            if section == "profile" and viewer == owner:
                result.update(pin_limit=_MAX_PROFILE_PINS, pinned_count=len(pins))
            return result

    def photo(self, viewer: str, story_id: str, mark_viewed: bool) -> str:
        return self.media(viewer, story_id, mark_viewed, photos_only=True)["content_b64"]

    def media(self, viewer: str, story_id: str, mark_viewed: bool, *, photos_only: bool = False) -> dict:
        if type(mark_viewed) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.stories_lock:
            now = self._now()
            story = self._require(story_id)
            if not self._visible(story, viewer, now):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            if photos_only and story.mime_type != "image/png":
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "This story contains a video.")
            try:
                photo = base64.b64encode(self._blobs.get(story.storage_key)).decode("ascii") if story.storage_key else story.content_b64
            except OSError:
                raise ServiceError(ErrorCode.UNKNOWN, "The story media could not be loaded.") from None
            if mark_viewed:
                self._replace_with_read(story, story, viewer, advance_read=True, record_view=True)
            return {"story_id": story_id, "mime_type": story.mime_type, "content_b64": photo}

    def mark_read(self, viewer: str, story_id: str, record_view: bool) -> dict:
        if type(record_view) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.stories_lock:
            story = self._require(story_id)
            if not self._visible(story, viewer, self._now()):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            updated = self._replace_with_read(
                story, story, viewer, advance_read=True, record_view=record_view,
            )
            return self._descriptor(updated, viewer)

    def reply_recipient(self, viewer: str, story_id: str) -> str:
        with self._state.stories_lock:
            story = self._require(story_id)
            if viewer == story.owner_user_id or not self._visible(story, viewer, self._now()):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            return story.owner_user_id

    def details(self, viewer: str, story_id: str) -> dict:
        with self._state.stories_lock:
            story = self._require(story_id)
            if not self._visible(story, viewer, self._now()):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            return self._descriptor(story, viewer)

    def albums(self, viewer: str, owner: str) -> dict:
        if not isinstance(owner, str) or len(owner) > 128:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        owner = owner or viewer
        own = owner == viewer
        now = self._now()
        with self._state.stories_lock, self._state.account_settings_lock, self._state.persistence_guard():
            stored = self._state.account_features.get(owner, {}).get("story_albums", {})
            user = self._state.users.get(owner)
            can_share = bool(user and user.public_user_id
                             and _ALBUM_NAME_PATTERN.fullmatch(user.public_username.casefold()))
            result = []
            for identifier, album in stored.get("albums", {}).items():
                stories = []
                for story_id in album["story_ids"]:
                    story = self._state.stories.get(story_id)
                    if story and story.owner_user_id == owner and (own or (story.on_profile and self._visible(story, viewer, now))):
                        stories.append(self._descriptor(story, viewer))
                if own or stories:
                    result.append({"album_id": identifier, "title": album["title"], "stories": stories})
            return {"owner_user_id": owner, "revision": stored.get("revision", 0) if own else 0,
                    "can_edit": own, "can_reorder": own, "can_share": can_share, "albums": result,
                    "has_own_stories": own and any(
                        story.owner_user_id == viewer for story in self._state.stories.values()
                    )}

    def album_link(self, viewer: str, owner: str, album_id: str) -> dict:
        """Return a current public-name link without recording a view or creating data."""
        if (not isinstance(owner, str) or len(owner) > 128
                or not isinstance(album_id, str) or not re.fullmatch(r"album_[0-9a-f]{32}", album_id)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.stories_lock, self._state.account_settings_lock, self._state.persistence_guard():
            return self._album_link(viewer, owner or viewer, album_id)

    def resolve_album_link(self, viewer: str, url: str) -> dict:
        """Resolve an exact current public username through the existing album visibility policy."""
        if not isinstance(url, str) or len(url) > 128:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        match = _ALBUM_LINK_PATTERN.fullmatch(url)
        missing = ServiceError(ErrorCode.UNKNOWN_MESSAGE, "This story album is no longer available.")
        if match is None:
            raise missing
        username, album_id = match.groups()
        with self._state.stories_lock, self._state.account_settings_lock, self._state.persistence_guard():
            owner = next((user.user_id for user in self._state.users.values()
                          if user.public_username.casefold() == username and user.public_user_id), None)
            if owner is None:
                raise missing
            return self._album_link(viewer, owner, album_id)

    def _album_link(self, viewer: str, owner: str, album_id: str) -> dict:
        # Call with domain locks and persistence guard held so a username rename
        # cannot publish an identity from a different snapshot than its album.
        missing = ServiceError(ErrorCode.UNKNOWN_MESSAGE, "This story album is no longer available.")
        user = self._state.users.get(owner)
        if user is None or not user.public_user_id:
            raise missing
        username = user.public_username.casefold()
        url = _ALBUM_LINK_PREFIX + username + "/a/" + album_id
        if _ALBUM_LINK_PATTERN.fullmatch(url) is None:
            raise missing
        album = next((item for item in self.albums(viewer, owner)["albums"]
                      if item["album_id"] == album_id), None)
        if album is None:
            raise missing
        return {"url": url, "owner_user_id": user.public_user_id,
                "owner_name": user.public_display_name, "album": album}

    def reorder_albums(self, actor: str, request: StoryAlbumsReorderRequestPayload) -> dict:
        ids = request.album_ids
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose all your albums once.")
        if (not isinstance(request.owner_user_id, str)
                or request.owner_user_id not in ("", actor)
                or type(request.revision) is not int or request.revision < 0
                or not isinstance(ids, list) or len(ids) > 100
                or any(not isinstance(value, str) for value in ids)
                or len(set(ids)) != len(ids)):
            raise invalid
        with self._state.stories_lock, self._state.account_settings_lock:
            features = self._state.account_features.get(actor)
            current = (features or {}).get("story_albums", {})
            if request.revision != current.get("revision", 0):
                raise ServiceError(ErrorCode.STORY_ALBUM_CONFLICT,
                                   "Story albums changed on another device.")
            albums = current.get("albums", {})
            if set(ids) != set(albums):
                raise invalid
            if ids == list(albums):
                return self.albums(actor, actor)
            self._state.account_features[actor] = {**(features or {}), "story_albums": {
                "revision": request.revision + 1,
                "albums": {identifier: albums[identifier] for identifier in ids},
            }}
            try:
                self._save()
            except ServiceError:
                if features is None:
                    self._state.account_features.pop(actor, None)
                else:
                    self._state.account_features[actor] = features
                raise
            return self.albums(actor, actor)

    def mutate_album(self, actor: str, request: StoryAlbumRequestPayload) -> dict:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid album title and your own stories.")
        if (request.operation not in ("create", "update", "delete") or type(request.revision) is not int or request.revision < 0
                or not isinstance(request.owner_user_id, str) or request.owner_user_id not in ("", actor)
                or not isinstance(request.album_id, str) or len(request.album_id) > 38):
            raise invalid
        with self._state.stories_lock, self._state.account_settings_lock:
            features = self._state.account_features.get(actor)
            current = (features or {}).get("story_albums", {})
            if request.revision != current.get("revision", 0):
                raise ServiceError(ErrorCode.STORY_ALBUM_CONFLICT, "Story albums changed on another device.")
            albums = dict(current.get("albums", {}))
            if request.operation == "create":
                if request.album_id or len(albums) >= 100:
                    raise invalid
                identifier = "album_" + secrets.token_hex(16)
                while identifier in albums:
                    identifier = "album_" + secrets.token_hex(16)
            elif request.album_id not in albums:
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE, "This story album no longer exists.")
            else:
                identifier = request.album_id
            if request.operation == "delete":
                del albums[identifier]
            else:
                title = request.title.strip() if isinstance(request.title, str) else ""
                ids = request.story_ids
                if (not 1 <= len(title) <= 48 or any(ord(char) < 32 or 0xD800 <= ord(char) <= 0xDFFF for char in title)
                        or len(title.encode("utf-16-le")) > 96 or not isinstance(ids, list) or len(ids) > 100
                        or any(not isinstance(value, str) or value not in self._state.stories
                               or self._state.stories[value].owner_user_id != actor for value in ids)
                        or len(set(ids)) != len(ids)):
                    raise invalid
                updated = {"title": title, "story_ids": list(ids)}
                if albums.get(identifier) == updated:
                    return self.albums(actor, actor)
                albums[identifier] = updated
            self._state.account_features[actor] = {**(features or {}), "story_albums": {
                "revision": request.revision + 1, "albums": albums,
            }}
            try:
                self._save()
            except ServiceError:
                if features is None:
                    self._state.account_features.pop(actor, None)
                else:
                    self._state.account_features[actor] = features
                raise
            return self.albums(actor, actor)

    def viewers(self, owner: str, story_id: str, liked_only: bool, before: str) -> dict:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid story viewers page.")
        if type(liked_only) is not bool or not isinstance(before, str) or len(before) > 160:
            raise invalid
        cursor = None
        if before:
            stamp, separator, rank = before.partition(".")
            if (not separator or not stamp.isascii() or not stamp.isdecimal()
                    or not rank.isascii() or not rank.isdecimal()):
                raise invalid
            cursor = (int(stamp), int(rank))
        with self._state.stories_lock:
            story = self._require(story_id)
            if story.owner_user_id != owner:
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            profiles = self._state.users.copy()
            entries = sorted(
                ((stamp, viewer) for viewer, stamp in story.views.items()
                 if viewer in profiles and (not liked_only or viewer in story.likes)),
                reverse=True,
            )
            counts = Counter()
            page = []
            for stamp, viewer in entries:
                rank = counts[stamp]
                counts[stamp] += 1
                if cursor is None or (-stamp, rank) > (-cursor[0], cursor[1]):
                    page.append((stamp, viewer, rank))
                    if len(page) == 31:
                        break
            has_more = len(page) == 31
            page = page[:30]
            return {"viewers": [
                {"user_id": profiles[viewer].public_user_id, "display_name": profiles[viewer].public_display_name,
                 "viewed_at_ms": stamp, "liked": viewer in story.likes}
                for stamp, viewer, _ in page
            ], "total": len(entries),
                "next_before": f"{page[-1][0]}.{page[-1][2]}" if has_more else ""}

    def set_like(self, viewer: str, story_id: str, liked: bool) -> dict:
        if type(liked) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.stories_lock:
            now = self._now()
            story = self._require(story_id)
            if not self._visible(story, viewer, now):
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            if story.owner_user_id == viewer:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "You can't like your own story.")
            updated = story
            if liked != (viewer in story.likes):
                likes = dict(story.likes)
                if liked:
                    likes[viewer] = now
                else:
                    del likes[viewer]
                updated = replace(story, likes=likes)
            updated = self._replace_with_read(
                story, updated, viewer, advance_read=liked, record_view=liked,
            )
            return self._descriptor(updated, viewer)

    def manage(self, owner: str, story_id: str, operation: str) -> dict:
        if not isinstance(operation, str) or operation not in {"delete", "add_to_profile", "remove_from_profile"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.stories_lock, self._state.account_settings_lock:
            story = self._require(story_id)
            if story.owner_user_id != owner:
                raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
            with self._state.persistence_guard():
                discarded = self._apply_management(owner, [story], operation)
            for key in discarded:
                self.discard_media(key)
            return ({"story_id": story_id, "removed": True} if operation == "delete" else
                    {**self._descriptor(self._state.stories[story_id], owner), "removed": False})

    def manage_batch(self, owner: str, story_ids: list[str], operation: str, request_id: str) -> dict:
        if (not isinstance(operation, str) or operation not in {
                "delete", "add_to_profile", "remove_from_profile", "pin_to_top", "unpin_from_top"}
                or not isinstance(story_ids, list) or not 1 <= len(story_ids) <= 100
                or any(not isinstance(value, str) or len(value) != 38 or "\0" in value for value in story_ids)
                or len(set(story_ids)) != len(story_ids)
                or not isinstance(request_id, str) or re.fullmatch(r"[0-9a-f]{32}", request_id) is None):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose up to 100 valid own stories.")
        response = {"owner_user_id": owner, "operation": operation,
                    "managed_story_ids": list(story_ids), "request_id": request_id}
        with self._state.stories_lock, self._state.account_settings_lock:
            with self._state.persistence_guard():
                fingerprint = self._management_receipts.fingerprint(operation, story_ids)
                now = self._now()
                if self._management_receipts.replayed(owner, request_id, fingerprint, now):
                    return response
                stories = [self._require(identifier) for identifier in story_ids]
                if any(story.owner_user_id != owner for story in stories):
                    raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
                if operation in {"pin_to_top", "unpin_from_top"} and any(not story.on_profile for story in stories):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose stories on your profile.")
                receipt = self._management_receipts.prepare(owner, request_id, fingerprint, now)
                discarded = self._apply_management(owner, stories, operation, receipt)
            for key in discarded:
                self.discard_media(key)
            return response

    def _apply_management(self, owner: str, stories: list[StoryRecord], operation: str,
                          receipt: StoryManagementReceiptChange | None = None) -> list[str]:
        # The caller holds the Story/account locks and persistence guard. Build
        # every replacement before publishing any staged state to the snapshot.
        previous = {story.story_id: story for story in stories}
        features = receipt.previous if receipt else self._state.account_features.get(owner)
        updated_features = receipt.updated if receipt else features
        discarded = []
        replacements = {}
        pins = self._profile_pins(owner)
        updated_pins = pins
        if operation == "pin_to_top":
            added = sorted((story for story in stories if story.story_id not in pins),
                           key=lambda item: (item.publication_order, item.story_id), reverse=True)
            updated_pins = [story.story_id for story in added] + pins
            if len(updated_pins) > _MAX_PROFILE_PINS:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "You can pin up to 3 stories to your profile.")
        elif operation in {"delete", "remove_from_profile", "unpin_from_top"}:
            updated_pins = [identifier for identifier in pins if identifier not in previous]
        if updated_pins != pins:
            updated_features = {**(updated_features or {}), "story_profile_pins": updated_pins}
        if operation == "delete":
            collection = (features or {}).get("story_albums", {})
            albums = collection.get("albums", {})
            if any(previous.keys() & set(album["story_ids"]) for album in albums.values()):
                updated_albums = {
                    identifier: {**album, "story_ids": [value for value in album["story_ids"] if value not in previous]}
                    for identifier, album in albums.items()
                }
                updated_features = {**(updated_features or {}), "story_albums": {
                    "revision": collection["revision"] + 1, "albums": updated_albums,
                }}
            discarded = [story.storage_key for story in stories]
        elif operation in {"add_to_profile", "remove_from_profile"}:
            replacements = {identifier: replace(story, on_profile=operation == "add_to_profile")
                            for identifier, story in previous.items()}
        if operation == "delete":
            for identifier in previous:
                del self._state.stories[identifier]
        else:
            self._state.stories.update(replacements)
        if updated_features is not features:
            self._state.account_features[owner] = updated_features
        try:
            self._save()
        except ServiceError:
            self._state.stories.update(previous)
            if features is None:
                self._state.account_features.pop(owner, None)
            else:
                self._state.account_features[owner] = features
            raise
        return discarded

    def _profile_pins(self, owner: str) -> list[str]:
        values = self._state.account_features.get(owner, {}).get("story_profile_pins", [])
        if (not isinstance(values, list) or len(values) > _MAX_PROFILE_PINS
                or any(not isinstance(value, str) or len(value) != 38 for value in values)
                or len(set(values)) != len(values)):
            raise ServiceError(ErrorCode.UNKNOWN, "Profile Story pins could not be loaded.")
        return list(values)

    def _visible(self, story: StoryRecord, viewer: str, now: int) -> bool:
        owner = story.owner_user_id
        if owner == viewer:
            return True
        if (owner not in self._state.users or (now >= story.expires_at_ms and not story.on_profile)
                or any(entry.target_user_id == viewer for entry in self._state.blocked_users.get(owner, ()))
                or any(entry.target_user_id == owner for entry in self._state.blocked_users.get(viewer, ()))):
            return False
        if story.audience == "contacts":
            return viewer in self._state.contacts.get(owner, ())
        if story.audience == "selected":
            return viewer in story.allowed_user_ids
        return story.audience == "public"

    def _require(self, story_id: str) -> StoryRecord:
        if not isinstance(story_id, str) or len(story_id) != 38:
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
        story = self._state.stories.get(story_id)
        if story is None:
            raise ServiceError(ErrorCode.UNKNOWN_MESSAGE)
        return story

    def _is_read(self, story: StoryRecord, viewer: str) -> bool:
        boundary = self._state.story_read_boundaries.get((viewer, story.owner_user_id))
        return (viewer == story.owner_user_id or viewer in story.views
                or (boundary is not None and story.publication_order <= boundary))

    def _descriptor(self, story: StoryRecord, viewer: str) -> dict:
        own = viewer == story.owner_user_id
        return {
            "story_id": story.story_id, "owner_user_id": story.owner_user_id, "caption": story.caption,
            "created_at_ms": story.created_at_ms, "expires_at_ms": story.expires_at_ms,
            "on_profile": story.on_profile, "viewed": own or viewer in story.views,
            "audience": story.audience if own else "", "view_count": len(story.views) if own else -1,
            "liked": viewer in story.likes, "like_count": len(story.likes) if own else -1,
            "mime_type": story.mime_type,
            "publication_order": story.publication_order, "read": self._is_read(story, viewer),
            "pinned_to_top": story.on_profile and story.story_id in self._profile_pins(story.owner_user_id),
        }

    def _save(self) -> None:
        try:
            self._state.save_runtime_state()
        except Exception:
            raise ServiceError(ErrorCode.UNKNOWN, "The story could not be saved. Try again.") from None

    def _replace_with_read(
        self, previous: StoryRecord, updated: StoryRecord, viewer: str,
        *, advance_read: bool, record_view: bool,
    ) -> StoryRecord:
        key = (viewer, previous.owner_user_id)
        old_boundary = self._state.story_read_boundaries.get(key)
        boundary = old_boundary
        if viewer != previous.owner_user_id:
            if advance_read:
                boundary = max(old_boundary or 0, previous.publication_order)
            if record_view and viewer not in updated.views:
                updated = replace(updated, views={**updated.views, viewer: self._now()})
        if previous == updated and boundary == old_boundary:
            return updated
        with self._state.persistence_guard():
            if boundary != old_boundary:
                self._state.story_read_boundaries[key] = boundary
            try:
                if previous != updated:
                    self._replace(previous, updated)
                else:
                    self._save()
            except ServiceError:
                if old_boundary is None:
                    self._state.story_read_boundaries.pop(key, None)
                else:
                    self._state.story_read_boundaries[key] = old_boundary
                raise
        return updated

    def _replace(self, previous: StoryRecord, updated: StoryRecord) -> None:
        with self._state.persistence_guard():
            self._state.stories[previous.story_id] = updated
            try:
                self._save()
            except ServiceError:
                self._state.stories[previous.story_id] = previous
                raise

    def discard_media(self, storage_key: str) -> None:
        try:
            self._blobs.discard(storage_key)
        except OSError:
            pass
