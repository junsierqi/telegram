"""Message-owned unread reaction and public poll vote state.

These records are persisted with the original message, never as account
preferences or a second best-effort notification write.
"""
from __future__ import annotations

from dataclasses import asdict, dataclass, fields, replace
from typing import Literal
import uuid

ACTIVITY_KEY = "notification_activity"
ActivityKind = Literal["reaction", "poll_vote"]


@dataclass(frozen=True, slots=True)
class NotificationActivityRecord:
    event_id: str
    kind: ActivityKind
    actor_user_id: str
    version: int
    created_at_ms: int
    unread: bool = True
    emoji: str = ""
    option_index: int = -1
    attention: bool = True


_RECORD_FIELDS = frozenset(item.name for item in fields(NotificationActivityRecord))


def activity_records(message: dict) -> list[NotificationActivityRecord]:
    """Legacy messages have no activity. Ignore malformed private metadata."""
    value = message.get(ACTIVITY_KEY)
    if not isinstance(value, list):
        return []
    records = []
    for item in value:
        if not isinstance(item, dict):
            continue
        try:
            record = NotificationActivityRecord(**{key: value for key, value in item.items() if key in _RECORD_FIELDS})
        except TypeError:
            continue
        if (record.kind not in ("reaction", "poll_vote")
                or not isinstance(record.event_id, str) or not record.event_id
                or not isinstance(record.actor_user_id, str) or not record.actor_user_id
                or type(record.version) is not int or record.version < 1
                or type(record.created_at_ms) is not int or record.created_at_ms < 0
                or type(record.unread) is not bool or not isinstance(record.emoji, str)
                or type(record.option_index) is not int or type(record.attention) is not bool):
            continue
        records.append(record)
    return records


def replace_activity(message: dict, record: NotificationActivityRecord) -> None:
    # Replace the nested list; the message transaction retains the exact old
    # nested value until persistence succeeds.
    raw = message.get(ACTIVITY_KEY, [])
    raw = raw if isinstance(raw, list) else []
    entries = [dict(item) for item in raw if isinstance(item, dict)
               and (item.get("kind"), item.get("actor_user_id")) != (record.kind, record.actor_user_id)]
    previous = next((item for item in raw if isinstance(item, dict)
                     and (item.get("kind"), item.get("actor_user_id")) == (record.kind, record.actor_user_id)), {})
    entries.append({**previous, **asdict(record)})
    entries.sort(key=lambda item: (str(item.get("kind", "")), str(item.get("actor_user_id", ""))))
    message[ACTIVITY_KEY] = entries


def record_reaction(message: dict, actor: str, emoji: str, version: int, now_ms: int) -> None:
    if not actor or actor == message.get("sender_user_id"):
        return
    previous = next((item for item in activity_records(message)
                     if item.kind == "reaction" and item.actor_user_id == actor), None)
    reactions = message.get("reactions", {})
    active = [key for key, users in reactions.items() if actor in users]
    added = emoji in active
    if added:
        attention = len(active) == 1
        record = NotificationActivityRecord(
            "activity_" + uuid.uuid4().hex if attention or previous is None else previous.event_id,
            "reaction", actor, version, now_ms,
            unread=attention or previous is None or previous.unread,
            emoji=emoji, attention=attention,
        )
    elif previous is None:
        return
    else:
        record = replace(previous, version=version, unread=previous.unread and bool(active),
                         emoji=previous.emoji if previous.emoji in active else active[0] if active else "",
                         attention=False)
    replace_activity(message, record)


def record_poll_vote(message: dict, actor: str, previous_choices: list[int] | None,
                     version: int, now_ms: int) -> None:
    poll = message.get("poll", {})
    if (actor == message.get("sender_user_id") or not poll.get("public_votes")
            or (poll.get("hide_results") and not poll.get("closed"))):
        return
    choices = poll.get("votes", {}).get(actor, [])
    if not choices:
        return
    previous = next((item for item in activity_records(message)
                     if item.kind == "poll_vote" and item.actor_user_id == actor), None)
    if previous_choices is None:
        record = NotificationActivityRecord(
            "activity_" + uuid.uuid4().hex, "poll_vote", actor, version, now_ms,
            option_index=choices[0],
        )
    elif previous is not None:
        # Existing recent voters are not new voters. Update an outstanding
        # event without creating another notification after it was read.
        record = replace(previous, version=version, option_index=choices[0], attention=False)
    else:
        return
    replace_activity(message, record)
