from __future__ import annotations

from ..protocol import ErrorCode, ServiceError

MAX_PHOTO_BYTES = 8 * 1024 * 1024
MAX_PHOTO_SIDE = 4096


def validate_photo_metadata(filename: str, mime_type: str, size_bytes: int) -> None:
    if (not isinstance(filename, str) or not filename.strip() or len(filename) > 255
            or any(character in filename for character in ("\0", "/", "\\"))
            or mime_type != "image/png" or type(size_bytes) is not int or size_bytes <= 0):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    try:
        filename.encode("utf-8")
    except UnicodeError:
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from None
    if size_bytes > MAX_PHOTO_BYTES:
        raise ServiceError(ErrorCode.UPLOAD_TOO_LARGE)


def validate_photo_contents(contents: bytes) -> tuple[int, int]:
    dimensions = png_dimensions(contents)
    if (dimensions is None or not all(0 < value <= MAX_PHOTO_SIDE for value in dimensions)
            or max(dimensions) > 20 * min(dimensions)):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid photo.")
    return dimensions


def png_dimensions(image: bytes) -> tuple[int, int] | None:
    """Read the existing bounded-photo PNG envelope; callers apply domain limits."""
    if (len(image) < 45 or not image.startswith(b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR")
            or not image.endswith(b"\x00\x00\x00\x00IEND\xaeB`\x82")):
        return None
    return int.from_bytes(image[16:20], "big"), int.from_bytes(image[20:24], "big")
