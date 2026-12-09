"""Stable private group mention recipients and viewer-only projections."""
from __future__ import annotations

import re
from collections.abc import Iterable, Mapping
from urllib.parse import unquote

from .media_read import media_unread, supports_media_read
from .state import ConversationRecord, TOMBSTONE_USER_ID, UserRecord

MENTION_USERS = "mention_user_ids"
MENTION_READ_USERS = "mention_read_user_ids"
_HANDLE = re.compile(r"(?<![\w@/.:+-])@([A-Za-z][A-Za-z0-9_]{0,30}[A-Za-z0-9]|[A-Za-z])(?!\w)")
_ADDRESS = re.compile(r"(?:[A-Za-z][A-Za-z0-9+.-]*://|www\.)\S+|[\w.+-]+@[\w.-]+", re.UNICODE)


def resolve_mentions(
    conversation: ConversationRecord, message: dict, users: Mapping[str, UserRecord],
    visible: Iterable[dict],
) -> list[str]:
    """Resolve only at delivery/edit while the caller holds the persistence guard."""
    if conversation.effective_peer_kind != "group" or message.get("scheduled"):
        return []
    sender = message.get("sender_user_id")
    eligible = {uid for uid in conversation.participant_user_ids
                if uid != sender and uid != TOMBSTONE_USER_ID and uid in users}
    pin = message.get("pin_action")
    if isinstance(pin, dict):
        return sorted(eligible) if pin.get("notify_members") is True else []
    targets: set[str] = set()
    reply = message.get("reply_to_message_id")
    if reply:
        original = next((row for row in visible if row.get("message_id") == reply
                         and not row.get("deleted") and not row.get("scheduled")), None)
        if original is not None and original.get("sender_user_id") in eligible:
            targets.add(original["sender_user_id"])
    if any(message.get(key) for key in ("contact_card", "poll", "checklist", "call_action")):
        return sorted(targets)
    text = message.get("text", "")
    if not isinstance(text, str):
        return sorted(targets)
    # Formatting offsets use UTF-16, including astral characters before a mention.
    offsets = [0]
    for char in text:
        offsets.append(offsets[-1] + 1 + (ord(char) > 0xFFFF))
    excluded: list[tuple[int, int]] = [
        (offsets[match.start()], offsets[match.end()]) for match in _ADDRESS.finditer(text)
    ]
    explicit: list[tuple[str, int, int]] = []
    formatting = message.get("formatting") or {}
    for name, position, tag_name in (("spans", "offset", "tags"), ("blocks", "position", "tag")):
        for span in formatting.get(name, []):
            start, end = span[position], span[position] + span["length"]
            tags = span[tag_name].split("\\")
            protected = any(tag in ("`", "```") or "://" in tag for tag in tags)
            if protected:
                excluded.append((start, end))
            for tag in tags:
                if tag.startswith("mention://"):
                    explicit.append((unquote(tag[len("mention://"):]), start, end))
    for uid, start, end in explicit:
        # An explicit entity inside code/pre cannot override its enclosing code.
        code_overlap = any(
            span["offset"] < end and span["offset"] + span["length"] > start
            and any(tag in ("`", "```") for tag in span["tags"].split("\\"))
            for span in formatting.get("spans", [])
        ) or any(
            span["position"] < end and span["position"] + span["length"] > start
            and span["tag"] in ("`", "```") for span in formatting.get("blocks", [])
        )
        if uid in eligible and users[uid].public_user_id == uid and not code_overlap:
            targets.add(uid)
    handles = {users[uid].public_username.casefold(): uid for uid in eligible
               if users[uid].public_username}
    for match in _HANDLE.finditer(text):
        start, end = offsets[match.start()], offsets[match.end()]
        if not any(left < end and right > start for left, right in excluded):
            uid = handles.get(match[1].casefold())
            if uid is not None:
                targets.add(uid)
    return sorted(targets)


def initialize_mentions(
    conversation: ConversationRecord, message: dict, users: Mapping[str, UserRecord],
    visible: Iterable[dict], *, editing: bool = False,
) -> None:
    if message.get("scheduled") or conversation.effective_peer_kind != "group":
        return
    targets = resolve_mentions(conversation, message, users, visible)
    previous = message.get(MENTION_READ_USERS, []) if editing else []
    message[MENTION_USERS] = targets
    message[MENTION_READ_USERS] = [uid for uid in previous if uid in targets]


def mention_status(conversation: ConversationRecord, message: dict, viewer: str) -> dict | None:
    if not viewer or viewer not in conversation.participant_user_ids:
        return None
    targets = message.get(MENTION_USERS)
    if not isinstance(targets, list):
        return None
    mentioned = (conversation.effective_peer_kind == "group" and viewer in targets
                 and not message.get("deleted") and not message.get("scheduled"))
    unread = (media_unread(conversation, message, viewer) is True
              if supports_media_read(message) else viewer not in message.get(MENTION_READ_USERS, []))
    return {"user_id": viewer, "mentioned": mentioned, "unread": mentioned and unread,
            "pinned": isinstance(message.get("pin_action"), dict),
            "version": conversation.change_seq}


def conversation_mentions(
    conversation: ConversationRecord, viewer: str, visible: Iterable[dict],
) -> dict:
    statuses = [mention_status(conversation, message, viewer) for message in visible]
    unread = [status for status in statuses if status and status["unread"]]
    return {"conversation_id": conversation.conversation_id, "user_id": viewer,
            "unread_count": len(unread),
            "pinned_unread_count": sum(status["pinned"] for status in unread),
            "version": conversation.change_seq}
