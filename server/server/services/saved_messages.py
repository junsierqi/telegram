"""Owner-scoped, read-only grouping of durable Saved message copies."""

from __future__ import annotations

import base64
import binascii
import hashlib
import json
from dataclasses import dataclass

from ..protocol import ErrorCode, ServiceError
from ..state import ConversationRecord


@dataclass(frozen=True)
class SavedMessageGroupRecords:
    group_id: str
    kind: str
    source: str
    messages: list[dict]

    @property
    def sort_key(self) -> tuple[int, str]:
        return int(self.messages[-1]["created_at_ms"]), self.group_id


def invalid_saved_page() -> ServiceError:
    return ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid Saved Messages page.")


def saved_page_limit(limit: object) -> int:
    if type(limit) is not int or not 1 <= limit <= 100:
        raise invalid_saved_page()
    return limit


def saved_message_groups(conversation: ConversationRecord, actor: str,
                         visible: list[dict]) -> list[SavedMessageGroupRecords]:
    grouped: dict[tuple[str, str], list[dict]] = {}
    for message in visible:
        if message.get("deleted") or message.get("scheduled"):
            continue
        source = message.get("saved_source_conversation_id")
        if isinstance(source, str) and source and isinstance(message.get("saved_source_message_id"), str) and message["saved_source_message_id"]:
            identity = ("chat", source)
        elif message.get("forwarded_from_name"):
            identity = ("hidden_author", "")
        elif (author := message.get("forwarded_from_sender_user_id")) and author != actor:
            identity = ("author", author)
        else:
            identity = ("notes", actor)
        grouped.setdefault(identity, []).append(message)
    result = []
    for (kind, source), messages in grouped.items():
        # This stable namespace is not an authorization token. Readers must
        # resolve it again against the authenticated owner's current copies.
        identity = json.dumps([actor, conversation.conversation_id, kind, source],
                              ensure_ascii=False, separators=(",", ":"))
        group_id = "saved_group_" + hashlib.sha256(identity.encode("utf-8")).hexdigest()
        result.append(SavedMessageGroupRecords(group_id, kind, source, messages))
    return sorted(result, key=lambda group: group.sort_key, reverse=True)


def saved_group_page(groups: list[SavedMessageGroupRecords], actor: str, conversation_id: str,
                     before: object, limit: object) -> tuple[list[SavedMessageGroupRecords], str]:
    count = saved_page_limit(limit)
    if not isinstance(before, str) or len(before) > 512:
        raise invalid_saved_page()
    if before:
        try:
            decoded = base64.b64decode(before + "=" * (-len(before) % 4), altchars=b"-_", validate=True)
            cursor = json.loads(decoded)
            if (not isinstance(cursor, list) or len(cursor) != 4 or cursor[:2] != [actor, conversation_id]
                    or type(cursor[2]) is not int or cursor[2] < 0 or not isinstance(cursor[3], str)
                    or not cursor[3].startswith("saved_group_") or len(cursor[3]) != 76):
                raise invalid_saved_page()
            key = (cursor[2], cursor[3])
            groups = [group for group in groups if group.sort_key < key]
        except (ValueError, TypeError, binascii.Error, UnicodeError):
            raise invalid_saved_page() from None
    page = groups[:count]
    next_before = ""
    if len(groups) > len(page):
        timestamp, identifier = page[-1].sort_key
        cursor = json.dumps([actor, conversation_id, timestamp, identifier], separators=(",", ":"))
        next_before = base64.urlsafe_b64encode(cursor.encode("utf-8")).decode("ascii").rstrip("=")
    return page, next_before


def saved_group_history_page(group: SavedMessageGroupRecords, before: object,
                             limit: object) -> tuple[list[dict], str, bool]:
    count = saved_page_limit(limit)
    if not isinstance(before, str) or len(before) > 128:
        raise invalid_saved_page()
    end = len(group.messages)
    if before:
        positions = [index for index, message in enumerate(group.messages) if message["message_id"] == before]
        if not positions:
            raise invalid_saved_page()
        end = positions[0]
    start = max(0, end - count)
    page = group.messages[start:end]
    return page, page[0]["message_id"] if start and page else "", start > 0
