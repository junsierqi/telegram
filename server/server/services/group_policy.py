from enum import IntFlag


class GroupPermission(IntFlag):
    TEXT = 1 << 0
    PHOTO = 1 << 1
    VIDEO = 1 << 2
    MUSIC = 1 << 4
    VOICE = 1 << 5
    FILE = 1 << 6
    GIF = 1 << 7
    POLL = 1 << 9
    ADD_MEMBERS = 1 << 10
    PIN = 1 << 11
    CHANGE_INFO = 1 << 13


DEFAULT_GROUP_PERMISSIONS = int(
    GroupPermission.TEXT | GroupPermission.PHOTO | GroupPermission.VIDEO | GroupPermission.MUSIC
    | GroupPermission.VOICE | GroupPermission.FILE | GroupPermission.GIF | GroupPermission.POLL | GroupPermission.PIN
)
SUPPORTED_GROUP_PERMISSIONS = DEFAULT_GROUP_PERMISSIONS | GroupPermission.ADD_MEMBERS | GroupPermission.CHANGE_INFO
GROUP_SLOW_MODE_INTERVALS = (0, 10, 30, 60, 300, 900, 3600)


def attachment_permission(filename: str, mime_type: str) -> GroupPermission:
    mime = mime_type.split(";", 1)[0].strip().lower()
    if mime in ("image/gif", "application/x-tgsticker", "application/x-telegram-sticker"):
        return GroupPermission.GIF
    if mime.startswith("image/"):
        return GroupPermission.PHOTO
    if mime.startswith("video/"):
        return GroupPermission.VIDEO
    if mime.startswith("audio/"):
        return GroupPermission.VOICE if filename.lower().startswith("voice-message.") else GroupPermission.MUSIC
    return GroupPermission.FILE
