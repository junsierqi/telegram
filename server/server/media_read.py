"""Private message-scoped voice/video-note receipts and viewer projections."""
from __future__ import annotations

from .state import ConversationRecord, TOMBSTONE_USER_ID

MEDIA_READ_USERS = "media_read_user_ids"


def supports_media_read(message: dict) -> bool:
    document = message.get("document_media")
    return (isinstance(document, dict) and document.get("kind") in ("voice", "video_note")
            and bool(message.get("attachment_id")) and not message.get("deleted"))


def initialize_media_read(message: dict) -> None:
    if supports_media_read(message):
        message[MEDIA_READ_USERS] = []


def media_read_recipients(
    conversation: ConversationRecord, message: dict, reader: str,
) -> list[str]:
    users = [reader]
    sender = message.get("sender_user_id", "")
    if (conversation.effective_peer_kind == "user"
            and len(conversation.participant_user_ids) == 2
            and sender != reader and sender != TOMBSTONE_USER_ID
            and sender in conversation.participant_user_ids):
        users.append(sender)
    return users


def media_unread(
    conversation: ConversationRecord, message: dict, viewer: str,
) -> bool | None:
    readers = message.get(MEDIA_READ_USERS)
    if (not viewer or viewer not in conversation.participant_user_ids
            or not supports_media_read(message) or message.get("scheduled")
            or not isinstance(readers, list)
            or any(not isinstance(user, str) for user in readers)):
        return None
    if message.get("sender_user_id") != viewer:
        return viewer not in readers
    if (conversation.effective_peer_kind == "user"
            and len(conversation.participant_user_ids) == 2):
        return any(peer != viewer and peer != TOMBSTONE_USER_ID and peer not in readers
                   for peer in conversation.participant_user_ids)
    return False
