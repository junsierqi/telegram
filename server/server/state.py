from __future__ import annotations

import json
import os
import sqlite3
import tempfile
from collections.abc import Iterator
from contextlib import contextmanager
from dataclasses import asdict, dataclass, field, replace
from pathlib import Path
from threading import RLock

from .conference import ConferenceInviteRecord, ConferenceMediaRoute, ConferenceRecord, ConferenceRoom
from .crypto import hash_password
from .profile_names import profile_full_name
from .media_library import GifLibraryRecord, SavedGifRecord
from .sticker_library import (
    StickerAssetRecord, StickerCatalogRecord, StickerLibraryRecord, StickerSetRecord,
)
from .repositories import PostgresStateRepository
from .notification_tones import NotificationToneRecord
from .message_sends import MessageSendReceipt
from .poll_records import (
    PollRecord, poll_message_bindings, prune_poll_records, read_poll_records,
    referenced_poll_records, stored_poll_message,
)
from .sqlite_snapshot import replace_snapshot_rows

TOMBSTONE_USER_ID = "u_deleted"


class _ClosingConnection(sqlite3.Connection):
    def __exit__(self, exc_type, exc_value, traceback) -> bool:
        try:
            super().__exit__(exc_type, exc_value, traceback)
        finally:
            self.close()
        return False


@dataclass(slots=True)
class UserRecord:
    user_id: str
    username: str
    password_hash: str
    display_name: str
    # M94: TOTP 2FA. Empty string = 2FA disabled. When set, login requires
    # `two_fa_code` to satisfy the time-based 6-digit code derived from
    # this base32-encoded secret (RFC 6238). Persisted alongside the user
    # so password + secret travel together.
    two_fa_secret: str = ""
    # M101: profile avatar. Empty string = default/no avatar. The actual
    # bytes live in the chunked-upload attachment store; this field just
    # points at whichever attachment the user picked. Clients fetch
    # bytes via the existing ATTACHMENT_FETCH RPC.
    avatar_attachment_id: str = ""
    email: str = ""
    bio: str = ""
    profile_username: str | None = None
    profile_photos: list[str] = field(default_factory=list)
    profile_photo_revision: int = 0
    personal_channel_id: str = ""
    personal_channel_revision: int = 0
    first_name: str | None = None
    last_name: str | None = None

    def __post_init__(self) -> None:
        if self.first_name is None and self.last_name is None:
            return
        if profile_full_name(self.first_name, self.last_name) != self.display_name:
            raise ValueError("Profile parts do not match the public name")

    @property
    def public_username(self) -> str:
        return self.login_username if self.profile_username is None else self.profile_username

    @property
    def login_username(self) -> str:
        return "" if self.username.startswith(("phone:", "email:")) else self.username

    @property
    def public_user_id(self) -> str:
        if self.username.startswith("phone:"):
            legacy_id = "u_phone_" + self.username.removeprefix("phone:+")
            if self.user_id == legacy_id or self.user_id.startswith(legacy_id + "_"):
                return ""
        return self.user_id

    @property
    def public_display_name(self) -> str:
        # Older phone sign-ups put the verified number in the display name.
        if (self.first_name is None and self.username.startswith("phone:")
                and self.display_name == self.username.removeprefix("phone:")):
            return "New user"
        return self.display_name


@dataclass(slots=True)
class DeviceRecord:
    device_id: str
    user_id: str
    label: str
    platform: str
    trusted: bool = True
    active: bool = True
    can_host: bool = True
    can_view: bool = True


@dataclass(slots=True)
class SessionRecord:
    session_id: str
    user_id: str
    device_id: str
    last_seen_at: float = 0.0
    calls_disabled: bool = False

    def __post_init__(self) -> None:
        if type(self.calls_disabled) is not bool:
            raise ValueError("Session calls_disabled must be a boolean")


@dataclass(slots=True)
class InviteLinkRecord:
    approval_required: bool
    expires_at_ms: int
    # Only explicitly retrievable primary grants retain their bearer token.
    creator_user_id: str = ""
    permanent_token: str = ""


@dataclass(slots=True)
class JoinRequestRecord:
    invite_id: str
    requested_at_ms: int


@dataclass(slots=True)
class ConversationRecord:
    conversation_id: str
    participant_user_ids: list[str] = field(default_factory=list)
    messages: list[dict[str, str]] = field(default_factory=list)
    title: str = ""
    read_markers: dict[str, str] = field(default_factory=dict)
    change_seq: int = 0
    changes: list[dict[str, object]] = field(default_factory=list)
    # M101: group avatar. Empty string = no custom avatar. Same model as
    # UserRecord.avatar_attachment_id — points at chunk-uploaded bytes.
    avatar_attachment_id: str = ""
    # M103: per-conversation roles. user_id -> "owner"|"admin"|"member".
    # The creator is the sole owner. Owners may promote/demote anyone;
    # admins may add/remove members but not other admins. Missing entries
    # default to "member" for backwards compatibility with old
    # conversations created before M103 (and seeded fixtures).
    roles: dict[str, str] = field(default_factory=dict)
    peer_kind: str = ""
    channel_username: str = ""
    channel_description: str = ""
    auto_delete_seconds: int = 0
    group_policy: dict[str, int | dict[str, str]] = field(default_factory=dict)
    invite_links: dict[str, InviteLinkRecord] = field(default_factory=dict)
    join_requests: dict[str, JoinRequestRecord] = field(default_factory=dict)

    @property
    def effective_peer_kind(self) -> str:
        if self.peer_kind in ("user", "group", "channel"):
            return self.peer_kind
        return "group" if self.roles or len(self.participant_user_ids) > 2 else "user"


@dataclass(slots=True)
class ConversationHistoryView:
    user_id: str
    conversation_id: str
    version: int
    hidden_from_list: bool
    hidden_message_ids: set[str] = field(default_factory=set)

    def to_payload(self) -> dict:
        return {
            "user_id": self.user_id, "conversation_id": self.conversation_id, "version": self.version,
            "hidden_from_list": self.hidden_from_list, "hidden_message_ids": sorted(self.hidden_message_ids),
        }


@dataclass(slots=True)
class RemoteSessionRecord:
    remote_session_id: str
    requester_user_id: str
    requester_device_id: str
    target_user_id: str
    target_device_id: str
    state: str
    relay_endpoint: str = ""
    relay_region: str = ""
    # M106 / D9: AES-256-GCM key shared by both peers for media-plane AEAD,
    # base64-encoded. Empty string == legacy plaintext relay (peers without
    # a key skip encryption). Generated on first request_rendezvous.
    relay_key_b64: str = ""


@dataclass(slots=True)
class CallRecord:
    """M109 voice/video call session.

    Lives only in memory for now — runtime restart drops in-flight calls,
    which is acceptable for a real-time channel. The same per-session
    AES-256-GCM relay key (M106) seals the call's media-plane traffic.
    """
    call_id: str
    caller_user_id: str
    caller_device_id: str
    callee_user_id: str
    callee_device_id: str
    kind: str  # "audio" | "video"
    state: str  # "ringing" | "accepted" | "declined" | "ended" | "canceled"
    ring_all_devices: bool = False
    relay_endpoint: str = ""
    relay_region: str = ""
    relay_key_b64: str = ""
    started_at_ms: int = 0
    accepted_at_ms: int = 0
    finished_at_ms: int = 0
    caller_media_registration: str = ""
    callee_media_registration: str = ""
    caller_session_id: str = ""
    callee_session_id: str = ""
    caller_lease_enabled: bool = False
    callee_lease_enabled: bool = False
    caller_deadline_ms: int = 0
    callee_deadline_ms: int = 0
    request_id: str = ""


@dataclass(slots=True)
class CallHistoryRecord:
    call_id: str
    caller_user_id: str
    callee_user_id: str
    kind: str
    outcome: str
    started_at_ms: int
    accepted_at_ms: int
    ended_at_ms: int
    hidden_for_user_ids: list[str] = field(default_factory=list)
    conversation_id: str = ""
    message_id: str = ""
    message_version: int = 0


@dataclass(slots=True)
class StoryRecord:
    story_id: str
    owner_user_id: str
    caption: str
    audience: str
    allowed_user_ids: list[str]
    created_at_ms: int
    expires_at_ms: int
    on_profile: bool
    content_b64: str
    views: dict[str, int] = field(default_factory=dict)
    storage_key: str = ""
    likes: dict[str, int] = field(default_factory=dict)
    mime_type: str = "image/png"
    publication_order: int = 0


@dataclass(slots=True)
class AttachmentRecord:
    attachment_id: str
    conversation_id: str
    uploader_user_id: str
    filename: str
    mime_type: str
    size_bytes: int
    content_b64: str = ""
    storage_key: str = ""


@dataclass(slots=True)
class AvatarBlobRecord:
    photo_id: str
    user_id: str | None
    conversation_id: str | None
    content_b64: str


@dataclass(slots=True)
class BlockedUserEntry:
    """M98: blocker_user_id put target_user_id on their block list at this
    timestamp. Stored as a flat list rather than a set so iteration order
    and JSON round-trip are deterministic."""
    target_user_id: str
    blocked_at_ms: int


@dataclass(slots=True)
class ConversationMuteEntry:
    """M98: per-(user, conversation) mute state.
       muted_until_ms == 0  -> not muted
       muted_until_ms == -1 -> muted forever (until explicit unmute)
       muted_until_ms == N  -> muted until wall-clock ms epoch N
    """
    user_id: str
    conversation_id: str
    muted_until_ms: int


@dataclass(slots=True)
class DraftRecord:
    """M99: per-(user, conversation) unsent message text. Updated on every
    DRAFT_SAVE; cleared on DRAFT_CLEAR or when the user sends the message
    via MESSAGE_SEND."""
    user_id: str
    conversation_id: str
    text: str
    reply_to_message_id: str
    updated_at_ms: int
    formatting: dict | None = None


@dataclass(slots=True)
class PushTokenRecord:
    """Mobile push registration: maps (user_id, device_id) to a platform-issued
    token (FCM/APNs/WNS). The server uses these to wake mobile clients when
    their TCP control plane is offline."""
    user_id: str
    device_id: str
    platform: str
    token: str
    registered_at_ms: int = 0


class InMemoryState:
    def __init__(
        self,
        state_file: str | None = None,
        db_file: str | None = None,
        pg_dsn: str | None = None,
        seed_defaults: bool = True,
    ) -> None:
        self._persistence_lock = RLock()
        self._state_file = Path(state_file).resolve() if state_file else None
        self._db_file = Path(db_file).resolve() if db_file else None
        self._pg_repository = PostgresStateRepository(pg_dsn) if pg_dsn else None
        self.users: dict[str, UserRecord] = {
            "u_alice": UserRecord(
                user_id="u_alice",
                username="alice",
                password_hash=hash_password("alice_pw"),
                display_name="Alice",
            ),
            "u_bob": UserRecord(
                user_id="u_bob",
                username="bob",
                password_hash=hash_password("bob_pw"),
                display_name="Bob",
            ),
        } if seed_defaults else {}
        self.devices: dict[str, DeviceRecord] = {
            "dev_alice_win": DeviceRecord(
                device_id="dev_alice_win",
                user_id="u_alice",
                label="Alice Desktop",
                platform="windows",
            ),
            "dev_bob_win": DeviceRecord(
                device_id="dev_bob_win",
                user_id="u_bob",
                label="Bob Desktop",
                platform="windows",
            ),
        } if seed_defaults else {}
        self.sessions: dict[str, SessionRecord] = {}
        self.message_send_receipts: dict[tuple[str, str], MessageSendReceipt] = {}
        self.poll_records: dict[str, PollRecord] = {}
        self.conversations: dict[str, ConversationRecord] = {
            "conv_alice_bob": ConversationRecord(
                conversation_id="conv_alice_bob",
                participant_user_ids=["u_alice", "u_bob"],
                messages=[
                    {
                        "message_id": "msg_1",
                        "sender_user_id": "u_alice",
                        "text": "hello from alice",
                    }
                ],
            )
        } if seed_defaults else {}
        self.remote_sessions: dict[str, RemoteSessionRecord] = {}
        # M109 voice/video calls — in-memory only; runtime restart drops
        # in-flight calls (acceptable for a real-time channel).
        self.calls: dict[str, CallRecord] = {}
        self.call_history: dict[str, CallHistoryRecord] = {}
        self.conferences: dict[str, ConferenceRecord] = {}
        self.conference_rooms: dict[str, ConferenceRoom] = {}
        self.conference_media_routes: dict[str, ConferenceMediaRoute] = {}
        self.conference_invitations: dict[str, ConferenceInviteRecord] = {}
        self.calls_lock = RLock()
        self.contacts: dict[str, list[str]] = {}
        # Per-owner contact display aliases, matching Telegram's edit-contact
        # model without changing the target user's global profile name.
        self.contact_aliases: dict[str, dict[str, str]] = {}
        self.contact_notes: dict[str, dict[str, dict[str, object]]] = {}
        self.contacts_lock = RLock()
        self.conversation_reports: list[dict[str, object]] = []
        self.account_settings: dict[str, dict[str, object]] = {}
        self.account_settings_lock = RLock()
        self.conversation_preferences_lock = RLock()
        self.account_features: dict[str, dict[str, object]] = {}
        self.gif_libraries: dict[str, GifLibraryRecord] = {}
        self.gif_libraries_lock = RLock()
        self.sticker_catalog = StickerCatalogRecord()
        self.sticker_libraries: dict[str, StickerLibraryRecord] = {}
        self.sticker_libraries_lock = RLock()
        self.stories: dict[str, StoryRecord] = {}
        self.story_source_orders: dict[str, int] = {}
        self.story_read_boundaries: dict[tuple[str, str], int] = {}
        self.stories_lock = RLock()
        self.attachments: dict[str, AttachmentRecord] = {}
        self.notification_tones: dict[str, NotificationToneRecord] = {}
        self.avatar_blobs: dict[str, AvatarBlobRecord] = {}
        # One registration per account, device and platform.
        self.push_tokens: list[PushTokenRecord] = []
        # M98: per-user block relations and conversation mute preferences.
        self.blocked_users: dict[str, list[BlockedUserEntry]] = {}
        self.conversation_mutes: dict[tuple[str, str], ConversationMuteEntry] = {}
        # M99: per-(user, conversation) drafts.
        self.drafts: dict[tuple[str, str], DraftRecord] = {}
        # M100: per-user pinned/archived flag sets keyed by user_id.
        # Held as set[str] of conversation_ids — sets give O(1) toggle
        # and natural dedup. Per-user, so bob pinning conv_alice_bob
        # does NOT pin alice's view of the same conversation.
        self.pinned_conversations: dict[str, set[str]] = {}
        self.archived_conversations: dict[str, set[str]] = {}
        self.conversation_preference_versions: dict[tuple[str, str], int] = {}
        self.conversation_unread_marks: dict[str, set[str]] = {}
        self.history_views: dict[tuple[str, str], ConversationHistoryView] = {}
        self._load_runtime_state()
        with poll_message_bindings(self.conversations.values(), self.poll_records,
                                   validate_embedded=True) as migrated:
            referenced = referenced_poll_records(self.conversations.values(), self.poll_records)
            orphaned = len(referenced) != len(self.poll_records)
            if migrated or orphaned:
                # New identities must be durable before a resumed session can
                # receive its first existing poll descriptor.
                self.save_runtime_state()

    @property
    def state_file(self) -> Path | None:
        return self._state_file

    @property
    def db_file(self) -> Path | None:
        return self._db_file

    @contextmanager
    def persistence_guard(self) -> Iterator[None]:
        # The caller restores its mutation on failure before releasing this
        # guard. Other whole-state snapshots cannot publish the staged values.
        # Acquire domain locks before this guard; saving must not enter services.
        with self._persistence_lock:
            yield

    def save_runtime_state(self) -> None:
        with self._persistence_lock:
            self._save_runtime_state_locked()

    def _save_runtime_state_locked(self) -> None:
        with poll_message_bindings(self.conversations.values(), self.poll_records):
            self._write_runtime_state()
            prune_poll_records(self.conversations.values(), self.poll_records)

    def _write_runtime_state(self) -> None:
        if self._pg_repository is not None:
            self._pg_repository.save(self._runtime_payload())
            return
        if self._db_file is not None:
            self._save_sqlite_state()
            return
        if self._state_file is None:
            return
        self._state_file.parent.mkdir(parents=True, exist_ok=True)
        payload = json.dumps(self._runtime_payload(), indent=2) + "\n"
        temporary_path = None
        try:
            with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", dir=self._state_file.parent,
                prefix=f".{self._state_file.name}.", suffix=".tmp", delete=False,
            ) as stream:
                temporary_path = Path(stream.name)
                stream.write(payload)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary_path, self._state_file)
        finally:
            if temporary_path is not None:
                temporary_path.unlink(missing_ok=True)

    def persist_session(self, record: SessionRecord) -> None:
        if self._pg_repository is not None:
            self._pg_repository.upsert_session(asdict(record))
            return
        self.save_runtime_state()

    def delete_session(self, session_id: str) -> None:
        self.sessions.pop(session_id, None)
        if self._pg_repository is not None:
            self._pg_repository.delete_session(session_id)
            return
        self.save_runtime_state()

    def persist_remote_session(self, record: RemoteSessionRecord) -> None:
        if self._pg_repository is not None:
            self._pg_repository.upsert_remote_session(asdict(record))
            return
        self.save_runtime_state()

    def _stored_conversation(self, conversation: ConversationRecord) -> dict:
        payload = asdict(replace(conversation, messages=[]))
        payload["messages"] = [stored_poll_message(message, self.poll_records)
                               for message in conversation.messages]
        return payload

    def _runtime_payload(self) -> dict:
        return {
            "users": [asdict(user) for user in self.users.values()],
            "devices": [asdict(device) for device in self.devices.values()],
            "conversations": [self._stored_conversation(conversation) for conversation in self.conversations.values()],
            "remote_sessions": [asdict(session) for session in self.remote_sessions.values()],
            "call_history": [asdict(call) for call in self.call_history.values()],
            "conferences": [asdict(record) for record in self.conferences.values()],
            "history_views": [view.to_payload() for view in self.history_views.values()],
            "sessions": [asdict(session) for session in self.sessions.values()],
            "message_send_receipts": [asdict(row) for row in self.message_send_receipts.values()],
            "poll_records": [asdict(record) for record in referenced_poll_records(
                self.conversations.values(), self.poll_records).values()],
            "contacts": {owner: list(targets) for owner, targets in self.contacts.items()},
            "contact_aliases": {
                owner: dict(aliases)
                for owner, aliases in self.contact_aliases.items()
            },
            "contact_notes": {owner: dict(notes) for owner, notes in self.contact_notes.items()},
            "conversation_reports": [dict(report) for report in self.conversation_reports],
            "account_settings": {
                user_id: dict(settings)
                for user_id, settings in self.account_settings.items()
            },
            "account_features": {
                user_id: dict(features)
                for user_id, features in self.account_features.items()
            },
            "stories": [asdict(story) for story in self.stories.copy().values()],
            "story_source_orders": self.story_source_orders.copy(),
            "story_read_boundaries": [
                {"viewer_user_id": viewer, "owner_user_id": owner, "last_order": order}
                for (viewer, owner), order in self.story_read_boundaries.copy().items()
            ],
            "gif_libraries": {user_id: asdict(value) for user_id, value in self.gif_libraries.copy().items()},
            "sticker_catalog": asdict(self.sticker_catalog),
            "sticker_libraries": {user_id: asdict(value) for user_id, value in self.sticker_libraries.copy().items()},
            "attachments": [asdict(att) for att in self.attachments.values()],
            "notification_tones": [asdict(tone) for tone in self.notification_tones.values()],
            "avatar_blobs": [asdict(photo) for photo in self.avatar_blobs.values()],
            "blocked_users": [
                {"owner_user_id": owner, **asdict(entry)}
                for owner, entries in self.blocked_users.items() for entry in entries
            ],
            "conversation_mutes": [asdict(entry) for entry in self.conversation_mutes.values()],
            "push_tokens": [asdict(token) for token in self.push_tokens],
            "drafts": [asdict(draft) for draft in self.drafts.values()],
            "conversation_flags": self._conversation_flag_rows(),
            "conversation_unread_marks": [
                {"user_id": owner, "conversation_id": peer}
                for owner, peers in self.conversation_unread_marks.items() for peer in sorted(peers)
            ],
            "conversation_preference_versions": [
                {"user_id": owner, "conversation_id": peer, "version": version}
                for (owner, peer), version in self.conversation_preference_versions.items()
            ],
        }

    def _conversation_flag_rows(self) -> list[dict[str, str]]:
        return [
            {"user_id": user_id, "conversation_id": conversation_id, "flag": kind}
            for kind, owners in (("pinned", self.pinned_conversations), ("archived", self.archived_conversations))
            for user_id, conversations in owners.items()
            for conversation_id in sorted(conversations)
        ]

    def _load_runtime_state(self) -> None:
        if self._pg_repository is not None:
            payload = self._pg_repository.load()
            if payload is not None:
                self._apply_payload(payload)
            elif self.users:
                # Demo accounts and devices must exist before the first
                # session can be persisted using the PostgreSQL row path.
                self.save_runtime_state()
            return
        if self._db_file is not None:
            self._load_sqlite_state()
            return
        if self._state_file is None or not self._state_file.exists():
            return

        raw = self._state_file.read_text(encoding="utf-8")
        if not raw.strip():
            return

        self._apply_payload(json.loads(raw))

    def _upgrade_story_state(self) -> None:
        by_owner: dict[str, list[StoryRecord]] = {}
        for story in self.stories.values():
            by_owner.setdefault(story.owner_user_id, []).append(story)
        for owner, stories in by_owner.items():
            if any(story.publication_order <= 0 for story in stories):
                stories.sort(key=lambda story: (story.created_at_ms, story.story_id))
                for order, story in enumerate(stories, 1):
                    story.publication_order = order
            self.story_source_orders[owner] = max(
                self.story_source_orders.get(owner, 0),
                max(story.publication_order for story in stories),
            )
            for story in stories:
                for viewer in story.views:
                    if viewer != owner and viewer in self.users:
                        key = (viewer, owner)
                        self.story_read_boundaries[key] = max(
                            self.story_read_boundaries.get(key, 0), story.publication_order,
                        )
        for (_, owner), order in self.story_read_boundaries.items():
            self.story_source_orders[owner] = max(self.story_source_orders.get(owner, 0), order)

    def _apply_payload(self, payload: dict) -> None:
        self.poll_records = read_poll_records(payload.get("poll_records", []))
        users = payload.get("users", [])
        if "users" in payload:
            self.users = {
                entry["user_id"]: UserRecord(
                    user_id=entry["user_id"],
                    username=entry["username"],
                    password_hash=entry.get("password_hash")
                    or hash_password(entry["password"]),
                    display_name=entry["display_name"],
                    two_fa_secret=entry.get("two_fa_secret", ""),
                    avatar_attachment_id=entry.get("avatar_attachment_id", ""),
                    email=entry.get("email", ""),
                    bio=entry.get("bio", ""),
                    profile_username=entry.get("profile_username"),
                    profile_photos=list(entry.get("profile_photos", [])),
                    profile_photo_revision=int(entry.get("profile_photo_revision", 0)),
                    personal_channel_id=entry.get("personal_channel_id", ""),
                    personal_channel_revision=int(entry.get("personal_channel_revision", 0)),
                    first_name=entry.get("first_name"),
                    last_name=entry.get("last_name"),
                )
                for entry in users
            }

        devices = payload.get("devices", [])
        if "devices" in payload:
            self.devices = {
                entry["device_id"]: DeviceRecord(
                    device_id=entry["device_id"],
                    user_id=entry["user_id"],
                    label=entry.get("label", ""),
                    platform=entry.get("platform", "unknown"),
                    trusted=bool(entry.get("trusted", True)),
                    active=bool(entry.get("active", True)),
                    can_host=bool(entry.get("can_host", True)),
                    can_view=bool(entry.get("can_view", True)),
                )
                for entry in devices
            }

        conversations = payload.get("conversations", [])
        if "conversations" in payload:
            self.conversations = {
                entry["conversation_id"]: ConversationRecord(
                    conversation_id=entry["conversation_id"],
                    participant_user_ids=list(entry.get("participant_user_ids", [])),
                    messages=[
                        dict(message) for message in entry.get("messages", [])
                    ],
                    title=entry.get("title", ""),
                    read_markers=dict(entry.get("read_markers", {})),
                    change_seq=int(entry.get("change_seq", 0)),
                    changes=[dict(change) for change in entry.get("changes", [])],
                    roles=dict(entry.get("roles", {})),
                    avatar_attachment_id=entry.get("avatar_attachment_id", ""),
                    peer_kind=entry.get("peer_kind", ""),
                    channel_username=entry.get("channel_username", ""),
                    channel_description=entry.get("channel_description", ""),
                    auto_delete_seconds=int(entry.get("auto_delete_seconds", 0)),
                    group_policy=dict(entry.get("group_policy", {})),
                    invite_links={key: InviteLinkRecord(**record) for key, record in entry.get("invite_links", {}).items()},
                    join_requests={key: JoinRequestRecord(**record) for key, record in entry.get("join_requests", {}).items()},
                )
                for entry in conversations
            }

        receipts = {}
        for entry in payload.get("message_send_receipts", []):
            receipt = MessageSendReceipt(**entry)
            key = (receipt.user_id, receipt.request_id)
            if receipt.user_id not in self.users or key in receipts:
                raise ValueError("Invalid message send receipt ownership or duplicate identifier.")
            receipts[key] = receipt
        self.message_send_receipts = receipts

        remote_sessions = payload.get("remote_sessions", [])
        if remote_sessions:
            self.remote_sessions = {
                entry["remote_session_id"]: RemoteSessionRecord(
                    remote_session_id=entry["remote_session_id"],
                    requester_user_id=entry["requester_user_id"],
                    requester_device_id=entry["requester_device_id"],
                    target_user_id=entry["target_user_id"],
                    target_device_id=entry["target_device_id"],
                    state=entry["state"],
                    relay_endpoint=entry.get("relay_endpoint", ""),
                    relay_region=entry.get("relay_region", ""),
                    relay_key_b64=entry.get("relay_key_b64", ""),
                )
                for entry in remote_sessions
            }

        sessions = payload.get("sessions", [])
        if sessions:
            self.sessions = {
                entry["session_id"]: SessionRecord(
                    session_id=entry["session_id"],
                    user_id=entry["user_id"],
                    device_id=entry["device_id"],
                    last_seen_at=float(entry.get("last_seen_at", 0.0)),
                    calls_disabled=entry.get("calls_disabled", False),
                )
                for entry in sessions
            }

        contacts = payload.get("contacts", {})
        if contacts:
            self.contacts = {
                owner: [str(t) for t in targets]
                for owner, targets in contacts.items()
            }
        contact_aliases = payload.get("contact_aliases", {})
        if contact_aliases:
            self.contact_aliases = {
                str(owner): {
                    str(target): str(display_name)
                    for target, display_name in aliases.items()
                }
                for owner, aliases in contact_aliases.items()
                if isinstance(aliases, dict)
            }
        self.contact_notes = {owner: dict(notes) for owner, notes in payload.get("contact_notes", {}).items()}
        reports = payload.get("conversation_reports", [])
        if reports:
            self.conversation_reports = [
                dict(report)
                for report in reports
                if isinstance(report, dict)
            ]
        account_settings = payload.get("account_settings", {})
        if account_settings:
            self.account_settings = {
                str(user_id): dict(settings)
                for user_id, settings in account_settings.items()
                if isinstance(settings, dict)
            }
        account_features = payload.get("account_features", {})
        if account_features:
            self.account_features = {
                str(user_id): dict(features)
                for user_id, features in account_features.items()
                if isinstance(features, dict)
            }
        self.gif_libraries = {
            str(user_id): GifLibraryRecord(
                revision=value["revision"],
                items=[SavedGifRecord(**entry) for entry in value.get("items", [])],
            )
            for user_id, value in payload.get("gif_libraries", {}).items()
        }
        catalog = payload.get("sticker_catalog", {})
        self.sticker_catalog = StickerCatalogRecord(
            revision=catalog.get("revision", 1),
            sets={key: StickerSetRecord(**value) for key, value in catalog.get("sets", {}).items()},
            assets={key: StickerAssetRecord(**value) for key, value in catalog.get("assets", {}).items()},
        )
        self.sticker_libraries = {
            str(user_id): StickerLibraryRecord(**value)
            for user_id, value in payload.get("sticker_libraries", {}).items()
        }
        self.stories = {entry["story_id"]: StoryRecord(**entry) for entry in payload.get("stories", [])}
        self.story_source_orders = dict(payload.get("story_source_orders", {}))
        self.story_read_boundaries = {
            (entry["viewer_user_id"], entry["owner_user_id"]): entry["last_order"]
            for entry in payload.get("story_read_boundaries", [])
        }
        self._upgrade_story_state()

        self.blocked_users = {}
        for entry in payload.get("blocked_users", []):
            self.blocked_users.setdefault(entry["owner_user_id"], []).append(
                BlockedUserEntry(entry["target_user_id"], entry["blocked_at_ms"])
            )
        self.conversation_mutes = {
            (entry["user_id"], entry["conversation_id"]): ConversationMuteEntry(**entry)
            for entry in payload.get("conversation_mutes", [])
        }

        self.push_tokens = [PushTokenRecord(**entry) for entry in payload.get("push_tokens", [])]
        self.drafts = {
            (entry["user_id"], entry["conversation_id"]): DraftRecord(**entry)
            for entry in payload.get("drafts", [])
        }
        self.conversation_preference_versions = {}
        for entry in payload.get("conversation_preference_versions", []):
            version = entry["version"]
            if type(version) is not int or not 0 <= version <= 2147483647:
                raise ValueError("Invalid conversation preference version")
            self.conversation_preference_versions[(entry["user_id"], entry["conversation_id"])] = version
        self.conversation_unread_marks = {}
        for entry in payload.get("conversation_unread_marks", []):
            self.conversation_unread_marks.setdefault(entry["user_id"], set()).add(entry["conversation_id"])
        self.pinned_conversations = {}
        self.archived_conversations = {}
        flags = {"pinned": self.pinned_conversations, "archived": self.archived_conversations}
        for entry in payload.get("conversation_flags", []):
            owners = flags.get(entry["flag"])
            if owners is not None:
                owners.setdefault(entry["user_id"], set()).add(entry["conversation_id"])

        self.notification_tones = {
            entry["tone_id"]: NotificationToneRecord(**entry) for entry in payload.get("notification_tones", [])
        }
        attachments = payload.get("attachments", [])
        if attachments:
            self.attachments = {
                entry["attachment_id"]: AttachmentRecord(
                    attachment_id=entry["attachment_id"],
                    conversation_id=entry["conversation_id"],
                    uploader_user_id=entry["uploader_user_id"],
                    filename=entry["filename"],
                    mime_type=entry["mime_type"],
                    size_bytes=int(entry["size_bytes"]),
                    content_b64=entry.get("content_b64", ""),
                    storage_key=entry.get("storage_key", ""),
                )
                for entry in attachments
            }
        self.avatar_blobs = {entry["photo_id"]: AvatarBlobRecord(**entry) for entry in payload.get("avatar_blobs", [])}
        self.call_history = {entry["call_id"]: CallHistoryRecord(**entry) for entry in payload.get("call_history", [])}
        self.conferences = {
            entry["conference_id"]: ConferenceRecord(**entry)
            for entry in payload.get("conferences", [])
        }
        self.history_views = {
            (row["user_id"], row["conversation_id"]): ConversationHistoryView(
                user_id=row["user_id"], conversation_id=row["conversation_id"], version=int(row["version"]),
                hidden_from_list=bool(row["hidden_from_list"]), hidden_message_ids=set(row["hidden_message_ids"]),
            ) for row in payload.get("history_views", [])
        }

    def sessions_for_user(self, user_id: str) -> list[SessionRecord]:
        return [session for session in self.sessions.values() if session.user_id == user_id]

    def _connect_sqlite(self) -> sqlite3.Connection:
        if self._db_file is None:
            raise RuntimeError("db_file is not configured")
        self._db_file.parent.mkdir(parents=True, exist_ok=True)
        if sqlite3.sqlite_version_info < (3, 51, 3):
            header = b""
            if self._db_file.is_file():
                with self._db_file.open("rb") as database:
                    header = database.read(20)
            wal = self._db_file.with_name(self._db_file.name + "-wal")
            if ((header.startswith(b"SQLite format 3\x00") and 2 in header[18:20])
                    or (wal.is_file() and wal.stat().st_size)):
                raise sqlite3.DatabaseError("WAL state requires SQLite 3.51.3 or newer")
        conn = sqlite3.connect(str(self._db_file), factory=_ClosingConnection)
        try:
            conn.execute("PRAGMA foreign_keys = ON")
            if conn.execute("PRAGMA synchronous").fetchone()[0] < 2:
                conn.execute("PRAGMA synchronous = FULL")
            if (sqlite3.sqlite_version_info >= (3, 51, 3) and hasattr(conn, "setconfig")
                    and hasattr(sqlite3, "SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE")):
                conn.setconfig(sqlite3.SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, True)
                if conn.execute("PRAGMA journal_mode = WAL").fetchone()[0] != "wal":
                    raise sqlite3.DatabaseError("Could not enable durable SQLite WAL state")
                conn.execute("PRAGMA wal_autocheckpoint = 1000")
            return conn
        except BaseException:
            conn.close()
            raise

    def _ensure_sqlite_schema(self, conn: sqlite3.Connection) -> None:
        conn.executescript(
            """
            CREATE TABLE IF NOT EXISTS runtime_snapshots (
              snapshot_key TEXT PRIMARY KEY
            );
            CREATE TABLE IF NOT EXISTS users (
              user_id TEXT PRIMARY KEY,
              username TEXT NOT NULL,
              password_hash TEXT NOT NULL,
              display_name TEXT NOT NULL,
              two_fa_secret TEXT NOT NULL DEFAULT '',
              avatar_attachment_id TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS devices (
              device_id TEXT PRIMARY KEY,
              user_id TEXT NOT NULL,
              label TEXT NOT NULL,
              platform TEXT NOT NULL,
              trusted INTEGER NOT NULL,
              active INTEGER NOT NULL,
              can_host INTEGER NOT NULL,
              can_view INTEGER NOT NULL
            );
            CREATE TABLE IF NOT EXISTS sessions (
              session_id TEXT PRIMARY KEY,
              user_id TEXT NOT NULL,
              device_id TEXT NOT NULL,
              last_seen_at REAL NOT NULL,
              calls_disabled INTEGER NOT NULL DEFAULT 0 CHECK (calls_disabled IN (0, 1))
            );
            CREATE TABLE IF NOT EXISTS conversations (
              conversation_id TEXT PRIMARY KEY,
              participant_user_ids_json TEXT NOT NULL,
              messages_json TEXT NOT NULL,
              title TEXT NOT NULL,
              read_markers_json TEXT NOT NULL,
              change_seq INTEGER NOT NULL DEFAULT 0,
              changes_json TEXT NOT NULL DEFAULT '[]',
              roles_json TEXT NOT NULL DEFAULT '{}',
              avatar_attachment_id TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS remote_sessions (
              remote_session_id TEXT PRIMARY KEY,
              requester_user_id TEXT NOT NULL,
              requester_device_id TEXT NOT NULL,
              target_user_id TEXT NOT NULL,
              target_device_id TEXT NOT NULL,
              state TEXT NOT NULL,
              relay_endpoint TEXT NOT NULL,
              relay_region TEXT NOT NULL,
              relay_key_b64 TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS blocked_users (owner_user_id TEXT NOT NULL, target_user_id TEXT NOT NULL, blocked_at_ms BIGINT NOT NULL, PRIMARY KEY (owner_user_id, target_user_id));
            CREATE TABLE IF NOT EXISTS conversation_mutes (user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, muted_until_ms BIGINT NOT NULL, PRIMARY KEY (user_id, conversation_id));
            CREATE TABLE IF NOT EXISTS drafts (user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, text TEXT NOT NULL, reply_to_message_id TEXT NOT NULL, updated_at_ms BIGINT NOT NULL, PRIMARY KEY (user_id, conversation_id));
            CREATE TABLE IF NOT EXISTS conversation_flags (user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, flag TEXT NOT NULL, CHECK (flag IN ('pinned', 'archived')), PRIMARY KEY (user_id, conversation_id, flag));
            CREATE TABLE IF NOT EXISTS conversation_unread_marks (
                user_id TEXT NOT NULL, conversation_id TEXT NOT NULL,
                PRIMARY KEY (user_id, conversation_id)
            );
            CREATE TABLE IF NOT EXISTS conversation_preference_versions (
                user_id TEXT NOT NULL, conversation_id TEXT NOT NULL,
                version BIGINT NOT NULL CHECK (version >= 0 AND version <= 2147483647),
                PRIMARY KEY (user_id, conversation_id)
            );
            CREATE TABLE IF NOT EXISTS poll_records (
              poll_id TEXT PRIMARY KEY,
              creator_user_id TEXT NOT NULL,
              data_json TEXT NOT NULL
            );
            CREATE TABLE IF NOT EXISTS message_send_receipts (
              user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
              request_id TEXT NOT NULL, conversation_id TEXT NOT NULL,
              message_id TEXT NOT NULL, fingerprint TEXT NOT NULL,
              message_ids_json TEXT NOT NULL DEFAULT '[]',
              PRIMARY KEY (user_id, request_id)
            );
            CREATE TABLE IF NOT EXISTS contact_aliases (owner_user_id TEXT NOT NULL, target_user_id TEXT NOT NULL, display_name TEXT NOT NULL, PRIMARY KEY (owner_user_id, target_user_id));
            CREATE TABLE IF NOT EXISTS contact_notes (owner_user_id TEXT NOT NULL, target_user_id TEXT NOT NULL, payload TEXT NOT NULL, PRIMARY KEY (owner_user_id, target_user_id));
            CREATE TABLE IF NOT EXISTS conversation_reports (report_index BIGINT PRIMARY KEY, conversation_id TEXT NOT NULL, reporter_user_id TEXT NOT NULL, reason TEXT NOT NULL, comment TEXT NOT NULL, created_at_ms BIGINT NOT NULL);
            CREATE TABLE IF NOT EXISTS account_settings (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS account_features (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS gif_libraries (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS sticker_catalog (catalog_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS sticker_libraries (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS stories (story_id TEXT PRIMARY KEY, owner_user_id TEXT NOT NULL, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS story_source_orders (
                owner_user_id TEXT PRIMARY KEY, last_order INTEGER NOT NULL CHECK (last_order >= 0)
            );
            CREATE TABLE IF NOT EXISTS story_read_boundaries (
                viewer_user_id TEXT NOT NULL, owner_user_id TEXT NOT NULL,
                last_order INTEGER NOT NULL CHECK (last_order >= 0),
                PRIMARY KEY (viewer_user_id, owner_user_id)
            );
            CREATE TABLE IF NOT EXISTS call_history (call_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS conferences (conference_id TEXT PRIMARY KEY, payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS history_views (
              user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, payload TEXT NOT NULL,
              PRIMARY KEY (user_id, conversation_id)
            );
            CREATE TABLE IF NOT EXISTS push_tokens (user_id TEXT NOT NULL, device_id TEXT NOT NULL, platform TEXT NOT NULL, token TEXT NOT NULL, registered_at_ms BIGINT NOT NULL, PRIMARY KEY (user_id, device_id, platform));
            CREATE TABLE IF NOT EXISTS contacts (
              owner_user_id TEXT NOT NULL,
              target_user_id TEXT NOT NULL,
              PRIMARY KEY (owner_user_id, target_user_id)
            );
            CREATE TABLE IF NOT EXISTS attachments (
              attachment_id TEXT PRIMARY KEY,
              conversation_id TEXT NOT NULL,
              uploader_user_id TEXT NOT NULL,
              filename TEXT NOT NULL,
              mime_type TEXT NOT NULL,
              size_bytes INTEGER NOT NULL,
              content_b64 TEXT NOT NULL,
              storage_key TEXT NOT NULL
            );
            CREATE TABLE IF NOT EXISTS notification_tones (
              tone_id TEXT PRIMARY KEY, user_id TEXT NOT NULL, file_name TEXT NOT NULL,
              mime_type TEXT NOT NULL, size_bytes INTEGER NOT NULL, duration_ms INTEGER NOT NULL,
              sha256 TEXT NOT NULL, storage_key TEXT NOT NULL, created_at_ms BIGINT NOT NULL,
              UNIQUE (user_id, sha256)
            );
            CREATE TABLE IF NOT EXISTS avatar_blobs (
              photo_id TEXT PRIMARY KEY,
              user_id TEXT,
              conversation_id TEXT,
              content_b64 TEXT NOT NULL,
              CHECK ((user_id IS NULL) <> (conversation_id IS NULL))
            );
            """
        )
        columns = {
            row[1]
            for row in conn.execute("PRAGMA table_info(conversations)").fetchall()
        }
        if "change_seq" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN change_seq INTEGER NOT NULL DEFAULT 0")
        if "changes_json" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN changes_json TEXT NOT NULL DEFAULT '[]'")
        if "roles_json" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN roles_json TEXT NOT NULL DEFAULT '{}'")
        if "peer_kind" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN peer_kind TEXT NOT NULL DEFAULT ''")
        if "channel_username" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN channel_username TEXT NOT NULL DEFAULT ''")
        if "channel_description" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN channel_description TEXT NOT NULL DEFAULT ''")
        if "auto_delete_seconds" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN auto_delete_seconds INTEGER NOT NULL DEFAULT 0")
        if "group_policy_json" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN group_policy_json TEXT NOT NULL DEFAULT '{}'")
        if not any(row[1] == "message_ids_json" for row in conn.execute("PRAGMA table_info(message_send_receipts)")):
            conn.execute("ALTER TABLE message_send_receipts ADD COLUMN message_ids_json TEXT NOT NULL DEFAULT '[]'")
        if not any(row[1] == "formatting_json" for row in conn.execute("PRAGMA table_info(drafts)")):
            conn.execute("ALTER TABLE drafts ADD COLUMN formatting_json TEXT NOT NULL DEFAULT 'null'")
        if not any(row[1] == "message_ids_json" for row in conn.execute("PRAGMA table_info(conversation_reports)")):
            conn.execute("ALTER TABLE conversation_reports ADD COLUMN message_ids_json TEXT NOT NULL DEFAULT '[]'")
        if "invite_links_json" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN invite_links_json TEXT NOT NULL DEFAULT '{}'")
        if "join_requests_json" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN join_requests_json TEXT NOT NULL DEFAULT '{}'")
        conn.execute("CREATE UNIQUE INDEX IF NOT EXISTS conversations_channel_username "
                     "ON conversations(channel_username) WHERE channel_username <> ''")
        if "avatar_attachment_id" not in columns:
            conn.execute("ALTER TABLE conversations ADD COLUMN avatar_attachment_id TEXT NOT NULL DEFAULT ''")
        if not any(row[1] == "calls_disabled" for row in conn.execute("PRAGMA table_info(sessions)")):
            conn.execute("ALTER TABLE sessions ADD COLUMN calls_disabled INTEGER NOT NULL DEFAULT 0 "
                         "CHECK (calls_disabled IN (0, 1))")
        rs_columns = {
            row[1]
            for row in conn.execute("PRAGMA table_info(remote_sessions)").fetchall()
        }
        if "relay_key_b64" not in rs_columns:
            conn.execute("ALTER TABLE remote_sessions ADD COLUMN relay_key_b64 TEXT NOT NULL DEFAULT ''")

        user_columns = {row[1] for row in conn.execute("PRAGMA table_info(users)").fetchall()}
        if "two_fa_secret" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN two_fa_secret TEXT NOT NULL DEFAULT ''")
        if "avatar_attachment_id" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN avatar_attachment_id TEXT NOT NULL DEFAULT ''")
        if "email" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN email TEXT NOT NULL DEFAULT ''")
        if "bio" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN bio TEXT NOT NULL DEFAULT ''")
        if "profile_username" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN profile_username TEXT")
        if "profile_photos" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN profile_photos TEXT NOT NULL DEFAULT '[]'")
        if "profile_photo_revision" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN profile_photo_revision INTEGER NOT NULL DEFAULT 0")
        if "personal_channel_id" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN personal_channel_id TEXT NOT NULL DEFAULT ''")
        if "personal_channel_revision" not in user_columns:
            conn.execute("ALTER TABLE users ADD COLUMN personal_channel_revision INTEGER NOT NULL DEFAULT 0")
        for name in ("first_name", "last_name"):
            if name not in user_columns:
                conn.execute(f"ALTER TABLE users ADD COLUMN {name} TEXT")
        conn.execute("CREATE UNIQUE INDEX IF NOT EXISTS users_email ON users(email) WHERE email <> ''")

    def _save_sqlite_state(self) -> None:
        initialize_schema = self._db_file is not None and not self._db_file.exists()
        with self._connect_sqlite() as conn:
            if initialize_schema:
                self._ensure_sqlite_schema(conn)
            conn.execute("BEGIN IMMEDIATE")
            conn.execute("INSERT OR IGNORE INTO runtime_snapshots (snapshot_key) VALUES ('main')")
            replace_snapshot_rows(
                conn,
                "INSERT INTO contact_aliases (owner_user_id, target_user_id, display_name) VALUES (?, ?, ?)",
                [(owner, target, name) for owner, aliases in self.contact_aliases.items() for target, name in aliases.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO contact_notes (owner_user_id, target_user_id, payload) VALUES (?, ?, ?)",
                [(owner, target, json.dumps(note)) for owner, notes in self.contact_notes.items() for target, note in notes.items()],
            )
            replace_snapshot_rows(
                conn,
                """INSERT INTO conversation_reports
                   (report_index, conversation_id, reporter_user_id, reason, comment, created_at_ms, message_ids_json)
                   VALUES (?, ?, ?, ?, ?, ?, ?)""",
                [(i, item["conversation_id"], item["reporter_user_id"], item["reason"], item.get("comment", ""),
                  item.get("created_at_ms", 0), json.dumps(item.get("message_ids", [])))
                 for i, item in enumerate(self.conversation_reports)],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO account_settings (user_id, payload) VALUES (?, ?)",
                [(uid, json.dumps(value)) for uid, value in self.account_settings.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO account_features (user_id, payload) VALUES (?, ?)",
                [(uid, json.dumps(value)) for uid, value in self.account_features.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO gif_libraries (user_id, payload) VALUES (?, ?)",
                [(uid, json.dumps(asdict(value))) for uid, value in self.gif_libraries.copy().items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO sticker_catalog (catalog_id, payload) VALUES (?, ?)",
                [("global", json.dumps(asdict(self.sticker_catalog)))],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO sticker_libraries (user_id, payload) VALUES (?, ?)",
                [(uid, json.dumps(asdict(value))) for uid, value in self.sticker_libraries.copy().items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO stories (story_id, owner_user_id, payload) VALUES (?, ?, ?)",
                [(story.story_id, story.owner_user_id, json.dumps(asdict(story))) for story in self.stories.copy().values()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO story_source_orders (owner_user_id, last_order) VALUES (?, ?)",
                list(self.story_source_orders.copy().items()),
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO story_read_boundaries (viewer_user_id, owner_user_id, last_order) VALUES (?, ?, ?)",
                [(viewer, owner, order)
                 for (viewer, owner), order in self.story_read_boundaries.copy().items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO call_history (call_id, payload) VALUES (?, ?)",
                [(key, json.dumps(asdict(call))) for key, call in self.call_history.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO conferences (conference_id, payload) VALUES (?, ?)",
                [(key, json.dumps(asdict(record))) for key, record in self.conferences.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO history_views (user_id, conversation_id, payload) VALUES (?, ?, ?)",
                [(user_id, cid, json.dumps(view.to_payload())) for (user_id, cid), view in self.history_views.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO push_tokens (user_id, device_id, platform, token, registered_at_ms) VALUES (?, ?, ?, ?, ?)",
                [(row.user_id, row.device_id, row.platform, row.token, row.registered_at_ms)
                 for row in self.push_tokens],
            )
            replace_snapshot_rows(
                conn,
                """INSERT INTO drafts (user_id, conversation_id, text, reply_to_message_id, updated_at_ms, formatting_json)
                VALUES (?, ?, ?, ?, ?, ?)""",
                [(draft.user_id, draft.conversation_id, draft.text, draft.reply_to_message_id, draft.updated_at_ms,
                  json.dumps(draft.formatting)) for draft in self.drafts.values()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO conversation_flags (user_id, conversation_id, flag) VALUES (?, ?, ?)",
                [(row["user_id"], row["conversation_id"], row["flag"]) for row in self._conversation_flag_rows()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO conversation_unread_marks VALUES (?, ?)",
                [(owner, peer) for owner, peers in self.conversation_unread_marks.items() for peer in peers],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO conversation_preference_versions VALUES (?, ?, ?)",
                [(owner, peer, version)
                 for (owner, peer), version in self.conversation_preference_versions.items()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO blocked_users VALUES (?, ?, ?)",
                [(owner, entry.target_user_id, entry.blocked_at_ms)
                 for owner, entries in self.blocked_users.items() for entry in entries],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO conversation_mutes VALUES (?, ?, ?)",
                [(entry.user_id, entry.conversation_id, entry.muted_until_ms)
                 for entry in self.conversation_mutes.values()],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO users (user_id, username, password_hash, display_name, two_fa_secret, "
                "avatar_attachment_id, email, bio, profile_username, profile_photos, "
                "profile_photo_revision, personal_channel_id, personal_channel_revision, first_name, last_name) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                [
                    (
                        user.user_id, user.username, user.password_hash, user.display_name,
                        user.two_fa_secret, user.avatar_attachment_id, user.email, user.bio,
                        user.profile_username, json.dumps(user.profile_photos),
                        user.profile_photo_revision, user.personal_channel_id,
                        user.personal_channel_revision, user.first_name, user.last_name,
                    )
                    for user in self.users.values()
                ],
            )
            replace_snapshot_rows(
                conn,
                """
                INSERT INTO devices
                (device_id, user_id, label, platform, trusted, active, can_host, can_view)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                """,
                [
                    (
                        d.device_id,
                        d.user_id,
                        d.label,
                        d.platform,
                        int(d.trusted),
                        int(d.active),
                        int(d.can_host),
                        int(d.can_view),
                    )
                    for d in self.devices.values()
                ],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO sessions (session_id, user_id, device_id, last_seen_at, calls_disabled) "
                "VALUES (?, ?, ?, ?, ?)",
                [(s.session_id, s.user_id, s.device_id, s.last_seen_at, s.calls_disabled)
                 for s in self.sessions.values()],
            )
            replace_snapshot_rows(
                conn,
                """
                INSERT INTO conversations
                (conversation_id, participant_user_ids_json, messages_json, title, read_markers_json,
                 change_seq, changes_json, roles_json, avatar_attachment_id, peer_kind, channel_username,
                 invite_links_json, join_requests_json, channel_description, auto_delete_seconds, group_policy_json)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                [
                    (
                        c.conversation_id,
                        json.dumps(c.participant_user_ids),
                        json.dumps([stored_poll_message(message, self.poll_records)
                                    for message in c.messages]),
                        c.title,
                        json.dumps(c.read_markers),
                        c.change_seq,
                        json.dumps(c.changes),
                        json.dumps(c.roles),
                        c.avatar_attachment_id,
                        c.peer_kind,
                        c.channel_username,
                        json.dumps({key: asdict(record) for key, record in c.invite_links.items()}),
                        json.dumps({key: asdict(record) for key, record in c.join_requests.items()}),
                        c.channel_description,
                        c.auto_delete_seconds,
                        json.dumps(c.group_policy),
                    )
                    for c in self.conversations.values()
                ],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO poll_records (poll_id, creator_user_id, data_json) VALUES (?, ?, ?)",
                [(record.poll_id, record.creator_user_id, json.dumps(record.data))
                 for record in referenced_poll_records(self.conversations.values(), self.poll_records).values()],
            )
            replace_snapshot_rows(
                conn,
                """
                INSERT INTO remote_sessions
                (remote_session_id, requester_user_id, requester_device_id, target_user_id,
                 target_device_id, state, relay_endpoint, relay_region, relay_key_b64)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                [
                    (
                        r.remote_session_id,
                        r.requester_user_id,
                        r.requester_device_id,
                        r.target_user_id,
                        r.target_device_id,
                        r.state,
                        r.relay_endpoint,
                        r.relay_region,
                        r.relay_key_b64,
                    )
                    for r in self.remote_sessions.values()
                ],
            )
            replace_snapshot_rows(
                conn,
                "INSERT INTO contacts (owner_user_id, target_user_id) VALUES (?, ?)",
                [(owner, target) for owner, targets in self.contacts.items() for target in targets],
            )
            replace_snapshot_rows(
                conn,
                """
                INSERT INTO attachments
                (attachment_id, conversation_id, uploader_user_id, filename, mime_type,
                 size_bytes, content_b64, storage_key)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                """,
                [
                    (
                        a.attachment_id,
                        a.conversation_id,
                        a.uploader_user_id,
                        a.filename,
                        a.mime_type,
                        a.size_bytes,
                        a.content_b64,
                        a.storage_key,
                    )
                    for a in self.attachments.values()
                ],
            )
            replace_snapshot_rows(
                conn,
                """INSERT INTO notification_tones
                   (tone_id, user_id, file_name, mime_type, size_bytes, duration_ms, sha256, storage_key, created_at_ms)
                   VALUES (:tone_id, :user_id, :file_name, :mime_type, :size_bytes, :duration_ms,
                           :sha256, :storage_key, :created_at_ms)""",
                [asdict(tone) for tone in self.notification_tones.values()],
            )
            replace_snapshot_rows(
                conn,
                """INSERT INTO message_send_receipts
                   (user_id, request_id, conversation_id, message_id, fingerprint, message_ids_json)
                   VALUES (:user_id, :request_id, :conversation_id, :message_id, :fingerprint, :message_ids_json)""",
                [{**asdict(row), "message_ids_json": json.dumps(row.message_ids)}
                 for row in self.message_send_receipts.values()],
            )
            replace_snapshot_rows(conn, "INSERT INTO avatar_blobs (photo_id, user_id, conversation_id, content_b64) VALUES (?, ?, ?, ?)",
                             [(p.photo_id, p.user_id, p.conversation_id, p.content_b64) for p in self.avatar_blobs.values()])

    def _load_sqlite_state(self) -> None:
        if self._db_file is None:
            return
        with self._connect_sqlite() as conn:
            self._ensure_sqlite_schema(conn)
            conn.execute("BEGIN")
            user_rows = conn.execute(
                "SELECT user_id, username, password_hash, display_name, two_fa_secret, "
                "avatar_attachment_id, email, bio, profile_username, profile_photos, "
                "profile_photo_revision, personal_channel_id, personal_channel_revision, first_name, last_name FROM users"
            ).fetchall()
            if not user_rows and conn.execute(
                "SELECT 1 FROM runtime_snapshots WHERE snapshot_key = 'main'"
            ).fetchone() is None:
                return

            payload = {
                "users": [
                    {
                        "user_id": row[0],
                        "username": row[1],
                        "password_hash": row[2],
                        "display_name": row[3],
                        "two_fa_secret": row[4],
                        "avatar_attachment_id": row[5],
                        "email": row[6],
                        "bio": row[7],
                        "profile_username": row[8],
                        "profile_photos": json.loads(row[9]),
                        "profile_photo_revision": row[10],
                        "personal_channel_id": row[11],
                        "personal_channel_revision": row[12],
                        "first_name": row[13],
                        "last_name": row[14],
                    }
                    for row in user_rows
                ],
                "devices": [
                    {
                        "device_id": row[0],
                        "user_id": row[1],
                        "label": row[2],
                        "platform": row[3],
                        "trusted": bool(row[4]),
                        "active": bool(row[5]),
                        "can_host": bool(row[6]),
                        "can_view": bool(row[7]),
                    }
                    for row in conn.execute(
                        "SELECT device_id, user_id, label, platform, trusted, active, can_host, can_view FROM devices"
                    ).fetchall()
                ],
                "sessions": [
                    {
                        "session_id": row[0],
                        "user_id": row[1],
                        "device_id": row[2],
                        "last_seen_at": row[3],
                        "calls_disabled": bool(row[4]),
                    }
                    for row in conn.execute(
                        "SELECT session_id, user_id, device_id, last_seen_at, calls_disabled FROM sessions"
                    ).fetchall()
                ],
                "conversations": [
                    {
                        "conversation_id": row[0],
                        "participant_user_ids": json.loads(row[1]),
                        "messages": json.loads(row[2]),
                        "title": row[3],
                        "read_markers": json.loads(row[4]),
                        "change_seq": row[5],
                        "changes": json.loads(row[6]),
                        "roles": json.loads(row[7]),
                        "avatar_attachment_id": row[8],
                        "peer_kind": row[9],
                        "channel_username": row[10],
                        "invite_links": json.loads(row[11]),
                        "join_requests": json.loads(row[12]),
                        "channel_description": row[13],
                        "auto_delete_seconds": row[14],
                        "group_policy": json.loads(row[15]),
                    }
                    for row in conn.execute(
                        """
                        SELECT conversation_id, participant_user_ids_json, messages_json,
                               title, read_markers_json, change_seq, changes_json, roles_json, avatar_attachment_id,
                               peer_kind, channel_username, invite_links_json, join_requests_json, channel_description,
                               auto_delete_seconds, group_policy_json
                        FROM conversations
                        """
                    ).fetchall()
                ],
                "remote_sessions": [
                    {
                        "remote_session_id": row[0],
                        "requester_user_id": row[1],
                        "requester_device_id": row[2],
                        "target_user_id": row[3],
                        "target_device_id": row[4],
                        "state": row[5],
                        "relay_endpoint": row[6],
                        "relay_region": row[7],
                        "relay_key_b64": row[8],
                    }
                    for row in conn.execute(
                        """
                        SELECT remote_session_id, requester_user_id, requester_device_id,
                               target_user_id, target_device_id, state, relay_endpoint,
                               relay_region, relay_key_b64
                        FROM remote_sessions
                        """
                    ).fetchall()
                ],
                "contacts": {},
                "notification_tones": [
                    dict(zip(("tone_id", "user_id", "file_name", "mime_type", "size_bytes", "duration_ms",
                              "sha256", "storage_key", "created_at_ms"), row))
                    for row in conn.execute(
                        """SELECT tone_id, user_id, file_name, mime_type, size_bytes, duration_ms,
                                  sha256, storage_key, created_at_ms FROM notification_tones"""
                    )
                ],
                "attachments": [
                    {
                        "attachment_id": row[0],
                        "conversation_id": row[1],
                        "uploader_user_id": row[2],
                        "filename": row[3],
                        "mime_type": row[4],
                        "size_bytes": row[5],
                        "content_b64": row[6],
                        "storage_key": row[7],
                    }
                    for row in conn.execute(
                        """
                        SELECT attachment_id, conversation_id, uploader_user_id, filename,
                               mime_type, size_bytes, content_b64, storage_key
                        FROM attachments
                        """
                    ).fetchall()
                ],
                "avatar_blobs": [dict(zip(("photo_id", "user_id", "conversation_id", "content_b64"), row))
                                 for row in conn.execute("SELECT photo_id, user_id, conversation_id, content_b64 FROM avatar_blobs")],
            }
            contacts: dict[str, list[str]] = {}
            for owner, target in conn.execute(
                "SELECT owner_user_id, target_user_id FROM contacts ORDER BY owner_user_id, target_user_id"
            ).fetchall():
                contacts.setdefault(owner, []).append(target)
            payload["contacts"] = contacts
            payload["push_tokens"] = [
                dict(zip(("user_id", "device_id", "platform", "token", "registered_at_ms"), row))
                for row in conn.execute("SELECT user_id, device_id, platform, token, registered_at_ms FROM push_tokens ORDER BY registered_at_ms")
            ]
            payload["blocked_users"] = [
                dict(zip(("owner_user_id", "target_user_id", "blocked_at_ms"), row))
                for row in conn.execute(
                    "SELECT owner_user_id, target_user_id, blocked_at_ms FROM blocked_users ORDER BY blocked_at_ms, target_user_id"
                )
            ]
            payload["conversation_mutes"] = [
                dict(zip(("user_id", "conversation_id", "muted_until_ms"), row))
                for row in conn.execute("SELECT user_id, conversation_id, muted_until_ms FROM conversation_mutes")
            ]
            payload["drafts"] = [
                dict(zip(("user_id", "conversation_id", "text", "reply_to_message_id", "updated_at_ms"), row[:5]),
                     formatting=json.loads(row[5]))
                for row in conn.execute("SELECT user_id, conversation_id, text, reply_to_message_id, updated_at_ms, formatting_json FROM drafts")
            ]
            payload["conversation_flags"] = [
                dict(zip(('user_id', 'conversation_id', 'flag'), row))
                for row in conn.execute("SELECT user_id, conversation_id, flag FROM conversation_flags")
            ]
            payload["conversation_unread_marks"] = [
                dict(zip(("user_id", "conversation_id"), row))
                for row in conn.execute("SELECT user_id, conversation_id FROM conversation_unread_marks")
            ]
            payload["conversation_preference_versions"] = [
                dict(zip(("user_id", "conversation_id", "version"), row))
                for row in conn.execute(
                    "SELECT user_id, conversation_id, version FROM conversation_preference_versions"
                )
            ]
            contact_aliases = {}
            for owner, target, name in conn.execute("SELECT owner_user_id, target_user_id, display_name FROM contact_aliases"):
                contact_aliases.setdefault(owner, {})[target] = name
            payload["contact_aliases"] = contact_aliases
            contact_notes = {}
            for owner, target, note in conn.execute("SELECT owner_user_id, target_user_id, payload FROM contact_notes"):
                contact_notes.setdefault(owner, {})[target] = json.loads(note)
            payload["contact_notes"] = contact_notes
            conversation_reports = [
                dict(zip(("conversation_id", "reporter_user_id", "reason", "comment", "created_at_ms"), row[:5]),
                     **({"message_ids": ids} if (ids := json.loads(row[5])) else {}))
                for row in conn.execute("""SELECT conversation_id, reporter_user_id, reason, comment, created_at_ms,
                                           message_ids_json FROM conversation_reports ORDER BY report_index""")
            ]
            payload["conversation_reports"] = conversation_reports
            account_settings = {uid: json.loads(value) for uid, value in conn.execute("SELECT user_id, payload FROM account_settings")}
            payload["account_settings"] = account_settings
            account_features = {uid: json.loads(value) for uid, value in conn.execute("SELECT user_id, payload FROM account_features")}
            payload["account_features"] = account_features
            payload["gif_libraries"] = {
                uid: json.loads(value)
                for uid, value in conn.execute("SELECT user_id, payload FROM gif_libraries")
            }
            catalog = conn.execute("SELECT payload FROM sticker_catalog WHERE catalog_id = ?", ("global",)).fetchone()
            payload["sticker_catalog"] = json.loads(catalog[0]) if catalog else {}
            payload["sticker_libraries"] = {
                uid: json.loads(value)
                for uid, value in conn.execute("SELECT user_id, payload FROM sticker_libraries")
            }
            payload["stories"] = [json.loads(row[0]) for row in conn.execute("SELECT payload FROM stories")]
            payload["story_source_orders"] = dict(
                conn.execute("SELECT owner_user_id, last_order FROM story_source_orders")
            )
            payload["story_read_boundaries"] = [
                {"viewer_user_id": viewer, "owner_user_id": owner, "last_order": order}
                for viewer, owner, order in conn.execute(
                    "SELECT viewer_user_id, owner_user_id, last_order FROM story_read_boundaries")
            ]
            payload["call_history"] = [json.loads(row[0]) for row in conn.execute("SELECT payload FROM call_history")]
            payload["conferences"] = [json.loads(row[0]) for row in conn.execute("SELECT payload FROM conferences")]
            payload["history_views"] = [json.loads(row[0]) for row in conn.execute("SELECT payload FROM history_views")]
            payload["poll_records"] = [
                {"poll_id": identifier, "creator_user_id": creator, "data": json.loads(data)}
                for identifier, creator, data in conn.execute(
                    "SELECT poll_id, creator_user_id, data_json FROM poll_records")
            ]
            payload["message_send_receipts"] = [
                {**dict(zip(("user_id", "request_id", "conversation_id", "message_id", "fingerprint"), row[:5])),
                 "message_ids": json.loads(row[5])}
                for row in conn.execute(
                    "SELECT user_id, request_id, conversation_id, message_id, fingerprint, message_ids_json "
                    "FROM message_send_receipts")
            ]
            self._apply_payload(payload)
