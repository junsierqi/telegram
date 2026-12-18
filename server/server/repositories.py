from __future__ import annotations

import json
from typing import Any

from .profile_names import profile_full_name

POSTGRES_SCHEMA_VERSION = 41


class PostgresStateRepository:
    """PostgreSQL persistence boundary for the first production repository slice.

    Users, devices, sessions, conversations, messages, change logs, contacts,
    attachments and remote sessions are normalized so they can move toward real
    service repositories incrementally.
    """

    def __init__(self, dsn: str) -> None:
        self._dsn = dsn

    def _connect(self):
        try:
            import psycopg  # type: ignore[import-not-found]
        except ImportError as exc:
            raise RuntimeError(
                "PostgreSQL persistence requires the optional psycopg package. "
                "Install psycopg[binary] or use --db-file for SQLite."
            ) from exc
        return psycopg.connect(self._dsn)

    def ensure_schema(self) -> None:
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS schema_migrations (
                      version INTEGER PRIMARY KEY,
                      description TEXT NOT NULL,
                      applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS users (
                      user_id TEXT PRIMARY KEY,
                      username TEXT NOT NULL UNIQUE,
                      password_hash TEXT NOT NULL,
                      display_name TEXT NOT NULL,
                      two_fa_secret TEXT NOT NULL DEFAULT ''
                    )
                    """
                )
                cur.execute(
                    """
                    ALTER TABLE users ADD COLUMN IF NOT EXISTS two_fa_secret TEXT NOT NULL DEFAULT ''
                    """
                )
                cur.execute(
                    """
                    ALTER TABLE users ADD COLUMN IF NOT EXISTS avatar_attachment_id TEXT NOT NULL DEFAULT ''
                    """
                )
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS email TEXT NOT NULL DEFAULT ''")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS bio TEXT NOT NULL DEFAULT ''")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS profile_username TEXT")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS profile_photos TEXT NOT NULL DEFAULT '[]'")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS profile_photo_revision BIGINT NOT NULL DEFAULT 0")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS personal_channel_id TEXT NOT NULL DEFAULT ''")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS personal_channel_revision BIGINT NOT NULL DEFAULT 0")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS first_name TEXT")
                cur.execute("ALTER TABLE users ADD COLUMN IF NOT EXISTS last_name TEXT")
                cur.execute("CREATE UNIQUE INDEX IF NOT EXISTS users_email ON users(email) WHERE email <> ''")
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS devices (
                      device_id TEXT PRIMARY KEY,
                      user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      label TEXT NOT NULL,
                      platform TEXT NOT NULL,
                      trusted BOOLEAN NOT NULL,
                      active BOOLEAN NOT NULL,
                      can_host BOOLEAN NOT NULL,
                      can_view BOOLEAN NOT NULL
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS sessions (
                      session_id TEXT PRIMARY KEY,
                      user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      device_id TEXT NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
                      last_seen_at DOUBLE PRECISION NOT NULL,
                      calls_disabled BOOLEAN NOT NULL DEFAULT FALSE
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversations (
                      conversation_id TEXT PRIMARY KEY,
                      title TEXT NOT NULL,
                      participant_user_ids JSONB NOT NULL,
                      read_markers JSONB NOT NULL,
                      change_seq INTEGER NOT NULL,
                      roles JSONB NOT NULL DEFAULT '{}'::jsonb
                    )
                    """
                )
                cur.execute(
                    """
                    ALTER TABLE conversations ADD COLUMN IF NOT EXISTS roles JSONB NOT NULL DEFAULT '{}'::jsonb
                    """
                )
                cur.execute(
                    """
                    ALTER TABLE conversations ADD COLUMN IF NOT EXISTS avatar_attachment_id TEXT NOT NULL DEFAULT ''
                    """
                )
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS peer_kind TEXT NOT NULL DEFAULT ''")
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS channel_username TEXT NOT NULL DEFAULT ''")
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS channel_description TEXT NOT NULL DEFAULT ''")
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS auto_delete_seconds INTEGER NOT NULL DEFAULT 0")
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS group_policy JSONB NOT NULL DEFAULT '{}'::jsonb")
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS invite_links JSONB NOT NULL DEFAULT '{}'::jsonb")
                cur.execute("ALTER TABLE conversations ADD COLUMN IF NOT EXISTS join_requests JSONB NOT NULL DEFAULT '{}'::jsonb")
                cur.execute("CREATE UNIQUE INDEX IF NOT EXISTS conversations_channel_username "
                            "ON conversations(channel_username) WHERE channel_username <> ''")
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_messages (
                      conversation_id TEXT NOT NULL REFERENCES conversations(conversation_id) ON DELETE CASCADE,
                      message_index INTEGER NOT NULL,
                      message_id TEXT NOT NULL,
                      payload JSONB NOT NULL,
                      PRIMARY KEY (conversation_id, message_id),
                      UNIQUE (conversation_id, message_index)
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE INDEX IF NOT EXISTS idx_conversation_messages_order
                    ON conversation_messages (conversation_id, message_index)
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_changes (
                      conversation_id TEXT NOT NULL REFERENCES conversations(conversation_id) ON DELETE CASCADE,
                      change_index INTEGER NOT NULL,
                      version INTEGER NOT NULL,
                      payload JSONB NOT NULL,
                      PRIMARY KEY (conversation_id, change_index)
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE INDEX IF NOT EXISTS idx_conversation_changes_version
                    ON conversation_changes (conversation_id, version)
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS blocked_users (owner_user_id TEXT NOT NULL, target_user_id TEXT NOT NULL, blocked_at_ms BIGINT NOT NULL, PRIMARY KEY (owner_user_id, target_user_id))
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_mutes (user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, muted_until_ms BIGINT NOT NULL, PRIMARY KEY (user_id, conversation_id))
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS drafts (user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, text TEXT NOT NULL, reply_to_message_id TEXT NOT NULL, updated_at_ms BIGINT NOT NULL, PRIMARY KEY (user_id, conversation_id))
                    """
                )
                cur.execute("ALTER TABLE drafts ADD COLUMN IF NOT EXISTS formatting JSONB")
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_unread_marks (
                        user_id TEXT NOT NULL, conversation_id TEXT NOT NULL,
                        PRIMARY KEY (user_id, conversation_id)
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_preference_versions (
                        user_id TEXT NOT NULL, conversation_id TEXT NOT NULL,
                        version BIGINT NOT NULL CHECK (version >= 0 AND version <= 2147483647),
                        PRIMARY KEY (user_id, conversation_id)
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_flags (user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, flag TEXT NOT NULL, CHECK (flag IN ('pinned', 'archived')), PRIMARY KEY (user_id, conversation_id, flag))
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS contact_aliases (owner_user_id TEXT NOT NULL, target_user_id TEXT NOT NULL, display_name TEXT NOT NULL, PRIMARY KEY (owner_user_id, target_user_id))
                    """
                )
                cur.execute("""
                    CREATE TABLE IF NOT EXISTS contact_notes (
                        owner_user_id TEXT NOT NULL, target_user_id TEXT NOT NULL, payload TEXT NOT NULL,
                        PRIMARY KEY (owner_user_id, target_user_id)
                    )
                """)
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS conversation_reports (report_index BIGINT PRIMARY KEY, conversation_id TEXT NOT NULL, reporter_user_id TEXT NOT NULL, reason TEXT NOT NULL, comment TEXT NOT NULL, created_at_ms BIGINT NOT NULL)
                    """
                )
                cur.execute("ALTER TABLE conversation_reports ADD COLUMN IF NOT EXISTS message_ids JSONB NOT NULL DEFAULT '[]'::jsonb")
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS account_settings (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL)
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS account_features (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL)
                    """
                )
                cur.execute(
                    "CREATE TABLE IF NOT EXISTS gif_libraries (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL)"
                )
                cur.execute("CREATE TABLE IF NOT EXISTS sticker_catalog (catalog_id TEXT PRIMARY KEY, payload TEXT NOT NULL)")
                cur.execute("CREATE TABLE IF NOT EXISTS sticker_libraries (user_id TEXT PRIMARY KEY, payload TEXT NOT NULL)")
                cur.execute("CREATE TABLE IF NOT EXISTS stories (story_id TEXT PRIMARY KEY, owner_user_id TEXT NOT NULL, payload TEXT NOT NULL)")
                cur.execute("""CREATE TABLE IF NOT EXISTS story_source_orders (
                    owner_user_id TEXT PRIMARY KEY, last_order BIGINT NOT NULL CHECK (last_order >= 0)
                )""")
                cur.execute("""CREATE TABLE IF NOT EXISTS story_read_boundaries (
                    viewer_user_id TEXT NOT NULL, owner_user_id TEXT NOT NULL,
                    last_order BIGINT NOT NULL CHECK (last_order >= 0),
                    PRIMARY KEY (viewer_user_id, owner_user_id)
                )""")
                cur.execute("CREATE TABLE IF NOT EXISTS call_history (call_id TEXT PRIMARY KEY, payload TEXT NOT NULL)")
                cur.execute("CREATE TABLE IF NOT EXISTS conferences (conference_id TEXT PRIMARY KEY, payload TEXT NOT NULL)")
                cur.execute("""CREATE TABLE IF NOT EXISTS history_views (
                    user_id TEXT NOT NULL, conversation_id TEXT NOT NULL, payload TEXT NOT NULL,
                    PRIMARY KEY (user_id, conversation_id))""")
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS push_tokens (user_id TEXT NOT NULL, device_id TEXT NOT NULL, platform TEXT NOT NULL, token TEXT NOT NULL, registered_at_ms BIGINT NOT NULL, PRIMARY KEY (user_id, device_id, platform))
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS contacts (
                      owner_user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      target_user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      PRIMARY KEY (owner_user_id, target_user_id)
                    )
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS attachments (
                      attachment_id TEXT PRIMARY KEY,
                      conversation_id TEXT NOT NULL REFERENCES conversations(conversation_id) ON DELETE CASCADE,
                      uploader_user_id TEXT REFERENCES users(user_id) ON DELETE CASCADE,
                      filename TEXT NOT NULL,
                      mime_type TEXT NOT NULL,
                      size_bytes INTEGER NOT NULL,
                      content_b64 TEXT NOT NULL,
                      storage_key TEXT NOT NULL
                    )
                    """
                )
                cur.execute("""
                    CREATE TABLE IF NOT EXISTS notification_tones (
                      tone_id TEXT PRIMARY KEY,
                      user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      file_name TEXT NOT NULL, mime_type TEXT NOT NULL,
                      size_bytes INTEGER NOT NULL, duration_ms INTEGER NOT NULL,
                      sha256 TEXT NOT NULL, storage_key TEXT NOT NULL,
                      created_at_ms BIGINT NOT NULL, UNIQUE (user_id, sha256)
                    )
                """)
                cur.execute("""
                    CREATE TABLE IF NOT EXISTS avatar_blobs (
                      photo_id TEXT PRIMARY KEY,
                      user_id TEXT REFERENCES users(user_id) ON DELETE CASCADE,
                      conversation_id TEXT REFERENCES conversations(conversation_id) ON DELETE CASCADE,
                      content_b64 TEXT NOT NULL,
                      CHECK ((user_id IS NULL) <> (conversation_id IS NULL))
                    )
                """)
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS remote_sessions (
                      remote_session_id TEXT PRIMARY KEY,
                      requester_user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      requester_device_id TEXT NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
                      target_user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      target_device_id TEXT NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
                      state TEXT NOT NULL,
                      relay_endpoint TEXT NOT NULL,
                      relay_region TEXT NOT NULL,
                      relay_key_b64 TEXT NOT NULL DEFAULT ''
                    )
                    """
                )
                # M106 migration parity with SQLite: older PG schemas lack
                # relay_key_b64; add it idempotently.
                cur.execute(
                    """
                    ALTER TABLE remote_sessions
                    ADD COLUMN IF NOT EXISTS relay_key_b64 TEXT NOT NULL DEFAULT ''
                    """
                )
                cur.execute(
                    """
                    CREATE TABLE IF NOT EXISTS runtime_snapshots (
                      snapshot_key TEXT PRIMARY KEY,
                      payload JSONB NOT NULL
                    )
                    """
                )
                cur.execute(
                    """CREATE TABLE IF NOT EXISTS poll_records (
                      poll_id TEXT PRIMARY KEY,
                      creator_user_id TEXT NOT NULL,
                      data JSONB NOT NULL
                    )"""
                )
                # Receipts retain their message/conversation identity after deletion.
                cur.execute(
                    """CREATE TABLE IF NOT EXISTS message_send_receipts (
                      user_id TEXT NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
                      request_id TEXT NOT NULL, conversation_id TEXT NOT NULL,
                      message_id TEXT NOT NULL, fingerprint TEXT NOT NULL,
                      PRIMARY KEY (user_id, request_id)
                    )"""
                )
                cur.execute("ALTER TABLE sessions ADD COLUMN IF NOT EXISTS calls_disabled BOOLEAN NOT NULL DEFAULT FALSE")
                cur.execute("ALTER TABLE message_send_receipts "
                            "ADD COLUMN IF NOT EXISTS message_ids JSONB NOT NULL DEFAULT '[]'::jsonb")
                cur.execute("SELECT COALESCE(MAX(version), 0) FROM schema_migrations")
                if cur.fetchone()[0] < 27:
                    cur.execute("ALTER TABLE attachments ALTER COLUMN uploader_user_id DROP NOT NULL")
                cur.execute(
                    """
                    INSERT INTO schema_migrations (version, description)
                    VALUES (%s, %s)
                    ON CONFLICT (version) DO NOTHING
                    """,
                    (
                        POSTGRES_SCHEMA_VERSION,
                        "retain complete ordinary photo-album send identities",
                    ),
                )

    def schema_version(self) -> int:
        self.ensure_schema()
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute("SELECT COALESCE(MAX(version), 0) FROM schema_migrations")
                row = cur.fetchone()
                return int(row[0] if row else 0)

    # ---- M129: per-entity transactional methods ----
    #
    # The legacy `save()` below is a DELETE-then-INSERT snapshot of every
    # table: simple but it makes any single-row update an O(N) write. The
    # `upsert_*` / `delete_*` methods here let callers (AuthService,
    # ChatService, RemoteSessionService) write one row in its own
    # transaction so unrelated state is undisturbed and locks are short.
    # ChatService still uses save() for the bulk path until the per-write
    # callsite refactor lands; both paths coexist safely.

    def upsert_user(self, record: dict[str, Any]) -> None:
        has_parts = "first_name" in record or "last_name" in record
        if has_parts:
            if "first_name" not in record or "last_name" not in record:
                raise ValueError("Both profile name fields are required")
            if record["first_name"] is not None or record["last_name"] is not None:
                if profile_full_name(record["first_name"], record["last_name"]) != record["display_name"]:
                    raise ValueError("Profile name fields do not match the public name")
        self.ensure_schema()
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute(
                    """
                    INSERT INTO users (user_id, username, password_hash, display_name, two_fa_secret, avatar_attachment_id, email, bio, profile_username, first_name, last_name)
                    VALUES (%(user_id)s, %(username)s, %(password_hash)s, %(display_name)s,
                            COALESCE(%(two_fa_secret)s, ''), COALESCE(%(avatar_attachment_id)s, ''), COALESCE(%(email)s, ''), COALESCE(%(bio)s, ''), %(profile_username)s, %(first_name)s, %(last_name)s)
                    ON CONFLICT (user_id) DO UPDATE SET
                        username = EXCLUDED.username,
                        password_hash = EXCLUDED.password_hash,
                        display_name = EXCLUDED.display_name,
                        two_fa_secret = COALESCE(%(two_fa_secret)s, users.two_fa_secret),
                        avatar_attachment_id = COALESCE(%(avatar_attachment_id)s, users.avatar_attachment_id),
                        email = COALESCE(%(email)s, users.email),
                        bio = COALESCE(%(bio)s, users.bio),
                        profile_username = COALESCE(%(profile_username)s, users.profile_username),
                        first_name = CASE WHEN %(has_name_parts)s THEN EXCLUDED.first_name
                            WHEN users.display_name = EXCLUDED.display_name THEN users.first_name ELSE NULL END,
                        last_name = CASE WHEN %(has_name_parts)s THEN EXCLUDED.last_name
                            WHEN users.display_name = EXCLUDED.display_name THEN users.last_name ELSE NULL END
                    """,
                    {**record, "two_fa_secret": record.get("two_fa_secret"),
                     "avatar_attachment_id": record.get("avatar_attachment_id"), "email": record.get("email"), "bio": record.get("bio"),
                     "profile_username": record.get("profile_username"), "has_name_parts": has_parts,
                     "first_name": record.get("first_name"), "last_name": record.get("last_name")},
                )

    def upsert_session(self, record: dict[str, Any]) -> None:
        self.ensure_schema()
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute(
                    """
                    INSERT INTO sessions (session_id, user_id, device_id, last_seen_at, calls_disabled)
                    VALUES (%(session_id)s, %(user_id)s, %(device_id)s, %(last_seen_at)s, %(calls_disabled)s)
                    ON CONFLICT (session_id) DO UPDATE SET
                        last_seen_at = EXCLUDED.last_seen_at,
                        calls_disabled = EXCLUDED.calls_disabled
                    """,
                    {**record, "calls_disabled": record.get("calls_disabled", False)},
                )

    def delete_session(self, session_id: str) -> None:
        self.ensure_schema()
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute("DELETE FROM sessions WHERE session_id = %s", (session_id,))

    def upsert_remote_session(self, record: dict[str, Any]) -> None:
        self.ensure_schema()
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute(
                    """
                    INSERT INTO remote_sessions (
                        remote_session_id, requester_user_id, requester_device_id,
                        target_user_id, target_device_id, state,
                        relay_endpoint, relay_region, relay_key_b64
                    ) VALUES (
                        %(remote_session_id)s, %(requester_user_id)s,
                        %(requester_device_id)s, %(target_user_id)s,
                        %(target_device_id)s, %(state)s,
                        %(relay_endpoint)s, %(relay_region)s, %(relay_key_b64)s
                    )
                    ON CONFLICT (remote_session_id) DO UPDATE SET
                        state = EXCLUDED.state,
                        relay_endpoint = EXCLUDED.relay_endpoint,
                        relay_region = EXCLUDED.relay_region,
                        relay_key_b64 = EXCLUDED.relay_key_b64
                    """,
                    record,
                )

    def save(self, payload: dict[str, Any]) -> None:
        self.ensure_schema()
        rest_payload: dict[str, Any] = {}
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute("DELETE FROM contact_aliases")
                cur.executemany(
                    "INSERT INTO contact_aliases (owner_user_id, target_user_id, display_name) VALUES (%s, %s, %s)",
                    [(owner, target, name) for owner, aliases in payload.get("contact_aliases", {}).items() for target, name in aliases.items()],
                )
                cur.execute("DELETE FROM contact_notes")
                cur.executemany(
                    "INSERT INTO contact_notes (owner_user_id, target_user_id, payload) VALUES (%s, %s, %s)",
                    [(owner, target, json.dumps(note)) for owner, notes in payload.get("contact_notes", {}).items() for target, note in notes.items()],
                )
                cur.execute("DELETE FROM conversation_reports")
                cur.executemany(
                    """INSERT INTO conversation_reports
                       (report_index, conversation_id, reporter_user_id, reason, comment, created_at_ms, message_ids)
                       VALUES (%s, %s, %s, %s, %s, %s, %s::jsonb)""",
                    [(i, item["conversation_id"], item["reporter_user_id"], item["reason"], item.get("comment", ""),
                      item.get("created_at_ms", 0), json.dumps(item.get("message_ids", [])))
                     for i, item in enumerate(payload.get("conversation_reports", []))],
                )
                cur.execute("DELETE FROM account_settings")
                cur.executemany(
                    "INSERT INTO account_settings (user_id, payload) VALUES (%s, %s)",
                    [(uid, json.dumps(value)) for uid, value in payload.get("account_settings", {}).items()],
                )
                cur.execute("DELETE FROM account_features")
                cur.executemany(
                    "INSERT INTO account_features (user_id, payload) VALUES (%s, %s)",
                    [(uid, json.dumps(value)) for uid, value in payload.get("account_features", {}).items()],
                )
                cur.execute("DELETE FROM gif_libraries")
                cur.executemany(
                    "INSERT INTO gif_libraries (user_id, payload) VALUES (%s, %s)",
                    [(uid, json.dumps(value)) for uid, value in payload.get("gif_libraries", {}).items()],
                )
                cur.execute("DELETE FROM sticker_catalog")
                cur.execute(
                    "INSERT INTO sticker_catalog (catalog_id, payload) VALUES (%s, %s)",
                    ("global", json.dumps(payload.get("sticker_catalog", {}))),
                )
                cur.execute("DELETE FROM sticker_libraries")
                cur.executemany(
                    "INSERT INTO sticker_libraries (user_id, payload) VALUES (%s, %s)",
                    [(uid, json.dumps(value)) for uid, value in payload.get("sticker_libraries", {}).items()],
                )
                cur.execute("DELETE FROM conferences")
                cur.executemany(
                    "INSERT INTO conferences (conference_id, payload) VALUES (%s, %s)",
                    [(row["conference_id"], json.dumps(row)) for row in payload.get("conferences", [])],
                )
                cur.execute("DELETE FROM call_history")
                cur.execute("DELETE FROM story_source_orders")
                cur.executemany(
                    "INSERT INTO story_source_orders (owner_user_id, last_order) VALUES (%s, %s)",
                    list(payload.get("story_source_orders", {}).items()),
                )
                cur.execute("DELETE FROM story_read_boundaries")
                cur.executemany(
                    "INSERT INTO story_read_boundaries (viewer_user_id, owner_user_id, last_order) VALUES (%s, %s, %s)",
                    [(row["viewer_user_id"], row["owner_user_id"], row["last_order"])
                     for row in payload.get("story_read_boundaries", [])],
                )
                cur.execute("DELETE FROM stories")
                cur.executemany(
                    "INSERT INTO stories (story_id, owner_user_id, payload) VALUES (%s, %s, %s)",
                    [(row["story_id"], row["owner_user_id"], json.dumps(row)) for row in payload.get("stories", [])],
                )
                cur.executemany(
                    "INSERT INTO call_history (call_id, payload) VALUES (%s, %s)",
                    [(row["call_id"], json.dumps(row)) for row in payload.get("call_history", [])],
                )
                cur.execute("DELETE FROM history_views")
                cur.executemany(
                    "INSERT INTO history_views (user_id, conversation_id, payload) VALUES (%s, %s, %s)",
                    [(row["user_id"], row["conversation_id"], json.dumps(row)) for row in payload.get("history_views", [])],
                )
                cur.execute("DELETE FROM push_tokens")
                cur.executemany(
                    "INSERT INTO push_tokens (user_id, device_id, platform, token, registered_at_ms) VALUES (%(user_id)s, %(device_id)s, %(platform)s, %(token)s, %(registered_at_ms)s)",
                    payload.get("push_tokens", []),
                )
                cur.execute("DELETE FROM drafts")
                cur.executemany(
                    """INSERT INTO drafts (user_id, conversation_id, text, reply_to_message_id, updated_at_ms, formatting)
                    VALUES (%(user_id)s, %(conversation_id)s, %(text)s, %(reply_to_message_id)s, %(updated_at_ms)s, %(formatting)s::jsonb)""",
                    [{**draft, "formatting": json.dumps(draft.get("formatting"))} for draft in payload.get("drafts", [])],
                )
                cur.execute("DELETE FROM conversation_unread_marks")
                cur.executemany(
                    "INSERT INTO conversation_unread_marks (user_id, conversation_id) "
                    "VALUES (%(user_id)s, %(conversation_id)s)", payload.get("conversation_unread_marks", []),
                )
                cur.execute("DELETE FROM conversation_preference_versions")
                cur.executemany(
                    "INSERT INTO conversation_preference_versions (user_id, conversation_id, version) "
                    "VALUES (%(user_id)s, %(conversation_id)s, %(version)s)",
                    payload.get("conversation_preference_versions", []),
                )
                cur.execute("DELETE FROM conversation_flags")
                cur.executemany(
                    "INSERT INTO conversation_flags (user_id, conversation_id, flag) VALUES (%(user_id)s, %(conversation_id)s, %(flag)s)",
                    payload.get("conversation_flags", []),
                )
                cur.execute("DELETE FROM blocked_users")
                cur.execute("DELETE FROM conversation_mutes")
                cur.executemany(
                    "INSERT INTO blocked_users VALUES (%(owner_user_id)s, %(target_user_id)s, %(blocked_at_ms)s)",
                    payload.get("blocked_users", []),
                )
                cur.executemany(
                    "INSERT INTO conversation_mutes VALUES (%(user_id)s, %(conversation_id)s, %(muted_until_ms)s)",
                    payload.get("conversation_mutes", []),
                )
                cur.execute("DELETE FROM remote_sessions")
                cur.execute("DELETE FROM notification_tones")
                cur.execute("DELETE FROM attachments")
                cur.execute("DELETE FROM avatar_blobs")
                cur.execute("DELETE FROM contacts")
                cur.execute("DELETE FROM poll_records")
                cur.execute("DELETE FROM message_send_receipts")
                cur.execute("DELETE FROM sessions")
                cur.execute("DELETE FROM devices")
                cur.execute("DELETE FROM users")
                cur.execute("DELETE FROM conversation_changes")
                cur.execute("DELETE FROM conversation_messages")
                cur.execute("DELETE FROM conversations")
                cur.executemany(
                    """
                    INSERT INTO users (user_id, username, password_hash, display_name, two_fa_secret,
                                       avatar_attachment_id, email, bio, profile_username, profile_photos,
                                       profile_photo_revision, personal_channel_id, personal_channel_revision,
                                       first_name, last_name)
                    VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s)
                    """,
                    [
                        (
                            user["user_id"], user["username"], user["password_hash"], user["display_name"],
                            user.get("two_fa_secret", ""), user.get("avatar_attachment_id", ""),
                            user.get("email", ""), user.get("bio", ""), user.get("profile_username"),
                            json.dumps(user.get("profile_photos", [])), user.get("profile_photo_revision", 0),
                            user.get("personal_channel_id", ""), user.get("personal_channel_revision", 0),
                            user.get("first_name"), user.get("last_name"),
                        )
                        for user in payload.get("users", [])
                    ],
                )
                cur.executemany(
                    """
                    INSERT INTO devices
                    (device_id, user_id, label, platform, trusted, active, can_host, can_view)
                    VALUES (%s, %s, %s, %s, %s, %s, %s, %s)
                    """,
                    [
                        (
                            d["device_id"],
                            d["user_id"],
                            d.get("label", ""),
                            d.get("platform", "unknown"),
                            bool(d.get("trusted", True)),
                            bool(d.get("active", True)),
                            bool(d.get("can_host", True)),
                            bool(d.get("can_view", True)),
                        )
                        for d in payload.get("devices", [])
                    ],
                )
                cur.executemany(
                    """
                    INSERT INTO sessions (session_id, user_id, device_id, last_seen_at, calls_disabled)
                    VALUES (%s, %s, %s, %s, %s)
                    """,
                    [
                        (
                            s["session_id"],
                            s["user_id"],
                            s["device_id"],
                            float(s.get("last_seen_at", 0.0)),
                            s.get("calls_disabled", False),
                        )
                        for s in payload.get("sessions", [])
                    ],
                )
                conversations = payload.get("conversations", [])
                cur.executemany(
                    """
                    INSERT INTO conversations
                    (conversation_id, title, participant_user_ids, read_markers, change_seq, roles, avatar_attachment_id,
                     peer_kind, channel_username, invite_links, join_requests, channel_description, auto_delete_seconds,
                     group_policy)
                    VALUES (%s, %s, %s::jsonb, %s::jsonb, %s, %s::jsonb, %s, %s, %s, %s::jsonb, %s::jsonb, %s, %s, %s::jsonb)
                    """,
                    [
                        (
                            c["conversation_id"],
                            c.get("title", ""),
                            json.dumps(c.get("participant_user_ids", [])),
                            json.dumps(c.get("read_markers", {})),
                            int(c.get("change_seq", 0)),
                            json.dumps(c.get("roles", {})),
                            c.get("avatar_attachment_id", ""),
                            c.get("peer_kind", ""),
                            c.get("channel_username", ""),
                            json.dumps(c.get("invite_links", {})),
                            json.dumps(c.get("join_requests", {})),
                            c.get("channel_description", ""),
                            int(c.get("auto_delete_seconds", 0)),
                            json.dumps(c.get("group_policy", {})),
                        )
                        for c in conversations
                    ],
                )
                cur.executemany(
                    """
                    INSERT INTO conversation_messages
                    (conversation_id, message_index, message_id, payload)
                    VALUES (%s, %s, %s, %s::jsonb)
                    """,
                    [
                        (
                            c["conversation_id"],
                            index,
                            str(message.get("message_id", "")),
                            json.dumps(message),
                        )
                        for c in conversations
                        for index, message in enumerate(c.get("messages", []))
                    ],
                )
                cur.executemany(
                    """
                    INSERT INTO conversation_changes
                    (conversation_id, change_index, version, payload)
                    VALUES (%s, %s, %s, %s::jsonb)
                    """,
                    [
                        (
                            c["conversation_id"],
                            index,
                            int(change.get("version", 0)),
                            json.dumps(change),
                        )
                        for c in conversations
                        for index, change in enumerate(c.get("changes", []))
                    ],
                )
                contacts = payload.get("contacts", {})
                cur.executemany(
                    """
                    INSERT INTO contacts (owner_user_id, target_user_id)
                    VALUES (%s, %s)
                    """,
                    [
                        (owner, target)
                        for owner, targets in contacts.items()
                        for target in targets
                    ],
                )
                cur.executemany(
                    """
                    INSERT INTO attachments
                    (attachment_id, conversation_id, uploader_user_id, filename, mime_type,
                     size_bytes, content_b64, storage_key)
                    VALUES (%s, %s, %s, %s, %s, %s, %s, %s)
                    """,
                    [
                        (
                            a["attachment_id"],
                            a["conversation_id"],
                            a["uploader_user_id"] or None,
                            a.get("filename", ""),
                            a.get("mime_type", "application/octet-stream"),
                            int(a.get("size_bytes", 0)),
                            a.get("content_b64", ""),
                            a.get("storage_key", ""),
                        )
                        for a in payload.get("attachments", [])
                    ],
                )
                cur.executemany(
                    "INSERT INTO avatar_blobs (photo_id, user_id, conversation_id, content_b64) VALUES (%s, %s, %s, %s)",
                    [(p["photo_id"], p["user_id"], p["conversation_id"], p["content_b64"]) for p in payload.get("avatar_blobs", [])],
                )
                cur.executemany(
                    """
                    INSERT INTO remote_sessions
                    (remote_session_id, requester_user_id, requester_device_id, target_user_id,
                     target_device_id, state, relay_endpoint, relay_region, relay_key_b64)
                    VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s)
                    """,
                    [
                        (
                            r["remote_session_id"],
                            r["requester_user_id"],
                            r["requester_device_id"],
                            r["target_user_id"],
                            r["target_device_id"],
                            r["state"],
                            r.get("relay_endpoint", ""),
                            r.get("relay_region", ""),
                            r.get("relay_key_b64", ""),
                        )
                        for r in payload.get("remote_sessions", [])
                    ],
                )
                cur.executemany(
                    """INSERT INTO notification_tones
                       (tone_id, user_id, file_name, mime_type, size_bytes, duration_ms, sha256, storage_key, created_at_ms)
                       VALUES (%(tone_id)s, %(user_id)s, %(file_name)s, %(mime_type)s, %(size_bytes)s,
                               %(duration_ms)s, %(sha256)s, %(storage_key)s, %(created_at_ms)s)""",
                    payload.get("notification_tones", []),
                )
                cur.executemany(
                    "INSERT INTO poll_records (poll_id, creator_user_id, data) VALUES (%s, %s, %s::jsonb)",
                    [(record["poll_id"], record["creator_user_id"], json.dumps(record["data"]))
                     for record in payload.get("poll_records", [])],
                )
                cur.executemany(
                    """INSERT INTO message_send_receipts
                       (user_id, request_id, conversation_id, message_id, fingerprint, message_ids)
                       VALUES (%(user_id)s, %(request_id)s, %(conversation_id)s, %(message_id)s,
                               %(fingerprint)s, %(message_ids_json)s::jsonb)""",
                    [{**row, "message_ids_json": json.dumps(row.get("message_ids", []))}
                     for row in payload.get("message_send_receipts", [])],
                )
                cur.execute(
                    """
                    INSERT INTO runtime_snapshots (snapshot_key, payload)
                    VALUES ('main', %s::jsonb)
                    ON CONFLICT (snapshot_key)
                    DO UPDATE SET payload = EXCLUDED.payload
                    """,
                    (json.dumps(rest_payload),),
                )

    def load(self) -> dict[str, Any] | None:
        self.ensure_schema()
        with self._connect() as conn:
            with conn.cursor() as cur:
                cur.execute("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY")
                cur.execute(
                    "SELECT user_id, username, password_hash, display_name, two_fa_secret, "
                    "avatar_attachment_id, email, bio, profile_username, profile_photos, "
                    "profile_photo_revision, personal_channel_id, personal_channel_revision, first_name, last_name FROM users"
                )
                users = [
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
                    for row in cur.fetchall()
                ]
                cur.execute("SELECT payload FROM runtime_snapshots WHERE snapshot_key = 'main'")
                snapshot_row = cur.fetchone()
                if not users and snapshot_row is None:
                    return None
                cur.execute(
                    """
                    SELECT device_id, user_id, label, platform, trusted, active, can_host, can_view
                    FROM devices
                    """
                )
                devices = [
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
                    for row in cur.fetchall()
                ]
                cur.execute("SELECT session_id, user_id, device_id, last_seen_at, calls_disabled FROM sessions")
                sessions = [
                    {
                        "session_id": row[0],
                        "user_id": row[1],
                        "device_id": row[2],
                        "last_seen_at": float(row[3]),
                        "calls_disabled": row[4],
                    }
                    for row in cur.fetchall()
                ]
                cur.execute(
                    """
                    SELECT conversation_id, title, participant_user_ids, read_markers, change_seq, roles, avatar_attachment_id,
                           peer_kind, channel_username, invite_links, join_requests, channel_description, auto_delete_seconds,
                           group_policy
                    FROM conversations
                    ORDER BY conversation_id
                    """
                )
                conversations = []
                for row in cur.fetchall():
                    participant_user_ids = row[2]
                    if isinstance(participant_user_ids, str):
                        participant_user_ids = json.loads(participant_user_ids)
                    read_markers = row[3]
                    if isinstance(read_markers, str):
                        read_markers = json.loads(read_markers)
                    roles = row[5]
                    if isinstance(roles, str):
                        roles = json.loads(roles)
                    conversations.append(
                        {
                            "conversation_id": row[0],
                            "title": row[1],
                            "participant_user_ids": list(participant_user_ids),
                            "read_markers": dict(read_markers),
                            "change_seq": int(row[4]),
                            "roles": dict(roles),
                            "avatar_attachment_id": row[6],
                            "peer_kind": row[7],
                            "channel_username": row[8],
                            "invite_links": json.loads(row[9]) if isinstance(row[9], str) else dict(row[9]),
                            "join_requests": json.loads(row[10]) if isinstance(row[10], str) else dict(row[10]),
                            "channel_description": row[11],
                            "auto_delete_seconds": row[12],
                            "group_policy": json.loads(row[13]) if isinstance(row[13], str) else dict(row[13]),
                            "messages": [],
                            "changes": [],
                        }
                    )
                conversations_by_id = {
                    conversation["conversation_id"]: conversation
                    for conversation in conversations
                }
                cur.execute(
                    """
                    SELECT conversation_id, payload
                    FROM conversation_messages
                    ORDER BY conversation_id, message_index
                    """
                )
                for conversation_id, message_payload in cur.fetchall():
                    if isinstance(message_payload, str):
                        message_payload = json.loads(message_payload)
                    if conversation_id in conversations_by_id:
                        conversations_by_id[conversation_id]["messages"].append(dict(message_payload))
                cur.execute(
                    """
                    SELECT conversation_id, payload
                    FROM conversation_changes
                    ORDER BY conversation_id, change_index
                    """
                )
                for conversation_id, change_payload in cur.fetchall():
                    if isinstance(change_payload, str):
                        change_payload = json.loads(change_payload)
                    if conversation_id in conversations_by_id:
                        conversations_by_id[conversation_id]["changes"].append(dict(change_payload))
                snapshot = snapshot_row[0] if snapshot_row else {}
                if isinstance(snapshot, str):
                    snapshot = json.loads(snapshot)
                if not conversations:
                    conversations = snapshot.get("conversations", [])
                cur.execute(
                    """
                    SELECT owner_user_id, target_user_id
                    FROM contacts
                    ORDER BY owner_user_id, target_user_id
                    """
                )
                contacts: dict[str, list[str]] = {}
                for owner, target in cur.fetchall():
                    contacts.setdefault(owner, []).append(target)
                if not contacts:
                    contacts = snapshot.get("contacts", {})
                cur.execute(
                    """
                    SELECT attachment_id, conversation_id, uploader_user_id, filename,
                           mime_type, size_bytes, content_b64, storage_key
                    FROM attachments
                    ORDER BY attachment_id
                    """
                )
                attachments = [
                    {
                        "attachment_id": row[0],
                        "conversation_id": row[1],
                        "uploader_user_id": row[2] or "",
                        "filename": row[3],
                        "mime_type": row[4],
                        "size_bytes": int(row[5]),
                        "content_b64": row[6],
                        "storage_key": row[7],
                    }
                    for row in cur.fetchall()
                ]
                if not attachments:
                    attachments = snapshot.get("attachments", [])
                cur.execute(
                    """
                    SELECT remote_session_id, requester_user_id, requester_device_id,
                           target_user_id, target_device_id, state, relay_endpoint, relay_region, relay_key_b64
                    FROM remote_sessions
                    ORDER BY remote_session_id
                    """
                )
                remote_sessions = [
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
                    for row in cur.fetchall()
                ]
                if not remote_sessions:
                    remote_sessions = snapshot.get("remote_sessions", [])
                cur.execute("SELECT owner_user_id, target_user_id, blocked_at_ms FROM blocked_users ORDER BY blocked_at_ms, target_user_id")
                blocked = [dict(zip(("owner_user_id", "target_user_id", "blocked_at_ms"), row))
                           for row in cur.fetchall()]
                cur.execute("SELECT user_id, conversation_id, muted_until_ms FROM conversation_mutes")
                mutes = [dict(zip(("user_id", "conversation_id", "muted_until_ms"), row))
                         for row in cur.fetchall()]
                cur.execute("SELECT user_id, conversation_id, text, reply_to_message_id, updated_at_ms, formatting FROM drafts")
                drafts = [dict(zip(("user_id", "conversation_id", "text", "reply_to_message_id", "updated_at_ms"), row[:5]),
                               formatting=json.loads(row[5]) if isinstance(row[5], str) else row[5])
                          for row in cur.fetchall()]
                cur.execute("SELECT user_id, conversation_id, flag FROM conversation_flags")
                conversation_flags = [dict(zip(('user_id', 'conversation_id', 'flag'), row)) for row in cur.fetchall()]
                cur.execute("SELECT user_id, conversation_id FROM conversation_unread_marks")
                unread_marks = [dict(zip(("user_id", "conversation_id"), row)) for row in cur.fetchall()]
                cur.execute("SELECT user_id, conversation_id, version FROM conversation_preference_versions")
                preference_versions = [
                    dict(zip(("user_id", "conversation_id", "version"), row))
                    for row in cur.fetchall()
                ]
                cur.execute("SELECT owner_user_id, target_user_id, display_name FROM contact_aliases")
                contact_aliases = {}
                for owner, target, name in cur.fetchall():
                    contact_aliases.setdefault(owner, {})[target] = name
                cur.execute("SELECT owner_user_id, target_user_id, payload FROM contact_notes")
                contact_notes = {}
                for owner, target, note in cur.fetchall():
                    contact_notes.setdefault(owner, {})[target] = json.loads(note)
                cur.execute("""SELECT conversation_id, reporter_user_id, reason, comment, created_at_ms,
                               message_ids FROM conversation_reports ORDER BY report_index""")
                conversation_reports = [
                    dict(zip(("conversation_id", "reporter_user_id", "reason", "comment", "created_at_ms"), row[:5]),
                         **({"message_ids": row[5]} if row[5] else {}))
                    for row in cur.fetchall()
                ]
                cur.execute("""SELECT tone_id, user_id, file_name, mime_type, size_bytes, duration_ms,
                                      sha256, storage_key, created_at_ms FROM notification_tones""")
                notification_tones = [
                    dict(zip(("tone_id", "user_id", "file_name", "mime_type", "size_bytes", "duration_ms",
                              "sha256", "storage_key", "created_at_ms"), row))
                    for row in cur.fetchall()
                ]
                cur.execute("SELECT user_id, payload FROM account_settings")
                account_settings = {uid: json.loads(value) for uid, value in cur.fetchall()}
                cur.execute("SELECT user_id, payload FROM account_features")
                account_features = {uid: json.loads(value) for uid, value in cur.fetchall()}
                cur.execute("SELECT user_id, payload FROM gif_libraries")
                gif_libraries = {uid: json.loads(value) for uid, value in cur.fetchall()}
                cur.execute("SELECT payload FROM sticker_catalog WHERE catalog_id = %s", ("global",))
                catalog = cur.fetchone()
                sticker_catalog = json.loads(catalog[0]) if catalog else {}
                cur.execute("SELECT user_id, payload FROM sticker_libraries")
                sticker_libraries = {uid: json.loads(value) for uid, value in cur.fetchall()}
                cur.execute("SELECT owner_user_id, last_order FROM story_source_orders")
                story_source_orders = dict(cur.fetchall())
                cur.execute("SELECT viewer_user_id, owner_user_id, last_order FROM story_read_boundaries")
                story_read_boundaries = [
                    {"viewer_user_id": viewer, "owner_user_id": owner, "last_order": order}
                    for viewer, owner, order in cur.fetchall()
                ]
                cur.execute("SELECT payload FROM stories")
                stories = [json.loads(row[0]) for row in cur.fetchall()]
                cur.execute("SELECT payload FROM call_history")
                call_history = [json.loads(row[0]) for row in cur.fetchall()]
                cur.execute("SELECT payload FROM conferences")
                conferences = [json.loads(row[0]) for row in cur.fetchall()]
                cur.execute("SELECT payload FROM history_views")
                history_views = [json.loads(row[0]) for row in cur.fetchall()]
                cur.execute("SELECT user_id, device_id, platform, token, registered_at_ms FROM push_tokens ORDER BY registered_at_ms")
                push_tokens = [
                    dict(zip(("user_id", "device_id", "platform", "token", "registered_at_ms"), row))
                    for row in cur.fetchall()
                ]
                cur.execute("SELECT photo_id, user_id, conversation_id, content_b64 FROM avatar_blobs")
                avatar_blobs = [dict(zip(("photo_id", "user_id", "conversation_id", "content_b64"), row)) for row in cur.fetchall()]
                cur.execute("SELECT user_id, request_id, conversation_id, message_id, fingerprint, message_ids "
                            "FROM message_send_receipts")
                message_send_receipts = [
                    dict(zip(("user_id", "request_id", "conversation_id", "message_id", "fingerprint", "message_ids"), row))
                    for row in cur.fetchall()
                ]
                cur.execute("SELECT poll_id, creator_user_id, data FROM poll_records")
                poll_records = [
                    {"poll_id": identifier, "creator_user_id": creator, "data": data}
                    for identifier, creator, data in cur.fetchall()
                ]
                return {
                    "poll_records": poll_records,
                    "message_send_receipts": message_send_receipts,
                    "push_tokens": push_tokens,
                    "contact_aliases": contact_aliases,
                    "contact_notes": contact_notes,
                    "conversation_reports": conversation_reports,
                    "account_settings": account_settings,
                    "account_features": account_features,
                    "gif_libraries": gif_libraries,
                    "sticker_catalog": sticker_catalog,
                    "sticker_libraries": sticker_libraries,
                    "stories": stories,
                    "story_source_orders": story_source_orders,
                    "story_read_boundaries": story_read_boundaries,
                    "call_history": call_history,
                    "conferences": conferences,
                    "history_views": history_views,
                    "conversation_flags": conversation_flags,
                    "conversation_preference_versions": preference_versions,
                    "conversation_unread_marks": unread_marks,
                    "drafts": drafts,
                    "blocked_users": blocked,
                    "conversation_mutes": mutes,
                    "users": users,
                    "devices": devices,
                    "sessions": sessions,
                    "conversations": conversations,
                    "remote_sessions": remote_sessions,
                    "contacts": contacts,
                    "attachments": attachments,
                    "notification_tones": notification_tones,
                    "avatar_blobs": avatar_blobs,
                }
