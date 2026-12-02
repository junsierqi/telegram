from enum import IntFlag


class GroupPermission(IntFlag):
    TEXT = 1 << 0
    PHOTO = 1 << 1
    VIDEO = 1 << 2
    VIDEO_NOTE = 1 << 3
    MUSIC = 1 << 4
    VOICE = 1 << 5
    FILE = 1 << 6
    GIF = 1 << 7
    POLL = 1 << 9
    ADD_MEMBERS = 1 << 10
    PIN = 1 << 11
    EDIT_OWN_TAG = 1 << 12
    CHANGE_INFO = 1 << 13


DEFAULT_GROUP_PERMISSIONS = int(
    GroupPermission.TEXT | GroupPermission.PHOTO | GroupPermission.VIDEO | GroupPermission.VIDEO_NOTE | GroupPermission.MUSIC
    | GroupPermission.VOICE | GroupPermission.FILE | GroupPermission.GIF | GroupPermission.POLL | GroupPermission.PIN
)
SUPPORTED_GROUP_PERMISSIONS = (DEFAULT_GROUP_PERMISSIONS | GroupPermission.ADD_MEMBERS | GroupPermission.CHANGE_INFO
                               | GroupPermission.EDIT_OWN_TAG)
GROUP_SLOW_MODE_INTERVALS = (0, 10, 30, 60, 300, 900, 3600)
GROUP_MEDIA_PERMISSIONS_VERSION = 2


def attachment_permission(
    filename: str, mime_type: str, document_media: dict | None = None,
) -> GroupPermission:
    kind = document_media.get("kind") if isinstance(document_media, dict) else None
    if kind == "file":
        return GroupPermission.FILE
    if kind in ("animation", "sticker"):
        return GroupPermission.GIF
    if kind == "voice":
        return GroupPermission.VOICE
    if kind == "music":
        return GroupPermission.MUSIC
    if kind == "video_note":
        return GroupPermission.VIDEO_NOTE
    name = filename.lower()
    mime = mime_type.split(";", 1)[0].strip().lower()
    if mime in ("image/gif", "application/x-tgsticker", "application/x-telegram-sticker"):
        return GroupPermission.GIF
    if mime.startswith("image/"):
        return GroupPermission.PHOTO
    if mime.startswith("video/"):
        return GroupPermission.VIDEO_NOTE if kind is None and name.startswith("video-message.") else GroupPermission.VIDEO
    if mime.startswith("audio/"):
        return GroupPermission.VOICE if kind is None and name.startswith("voice-message.") else GroupPermission.MUSIC
    return GroupPermission.FILE
