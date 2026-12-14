"""Validation for the optional document attributes carried by media messages."""

import struct
from typing import Any

from ..protocol import ErrorCode, ServiceError


_STICKER_MIME = {
    "webp": "image/webp",
    "tgs": "application/x-tgsticker",
    "webm": "video/webm",
}


def voice_document_from_wav(content: bytes) -> dict:
    """Validate the uncompressed RIFF format emitted by the existing recorder."""
    invalid = ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid voice recording.")
    if (not isinstance(content, bytes) or len(content) < 44 or content[:4] != b"RIFF"
            or content[8:12] != b"WAVE" or struct.unpack_from("<I", content, 4)[0] + 8 != len(content)):
        raise invalid
    offset = 12
    format_info = None
    data_size = None
    for _ in range(1024):
        if offset == len(content):
            break
        if offset + 8 > len(content):
            raise invalid
        tag = content[offset:offset + 4]
        size = struct.unpack_from("<I", content, offset + 4)[0]
        start, end = offset + 8, offset + 8 + size
        if end > len(content):
            raise invalid
        if tag == b"fmt ":
            if (format_info is not None or size not in (16, 18)
                    or (size == 18 and content[start + 16:end] != b"\0\0")):
                raise invalid
            format_info = struct.unpack_from("<HHIIHH", content, start)
        elif tag == b"data":
            if data_size is not None:
                raise invalid
            data_size = size
        # The current recorder and Python wave writer omit terminal data padding.
        offset = end if end == len(content) else end + (size & 1)
    if offset != len(content) or format_info is None or not data_size:
        raise invalid
    encoding, channels, rate, byte_rate, alignment, bits = format_info
    if (not 1 <= channels <= 8 or not 1000 <= rate <= 384000
            or (encoding == 1 and bits not in (8, 16, 24, 32))
            or (encoding == 3 and bits not in (32, 64)) or encoding not in (1, 3)
            or alignment != channels * (bits // 8) or byte_rate != rate * alignment
            or data_size % alignment):
        raise invalid
    frames = data_size // alignment
    if not frames or frames > rate * 300:
        raise invalid
    duration = (frames * 1000 + rate - 1) // rate
    return {"kind": "voice", "width": 0, "height": 0, "duration_ms": duration}


def validate_document_media(value: Any, mime_type: str) -> dict:
    if not isinstance(value, dict) or value.keys() - {
        "kind", "width", "height", "duration_ms", "sticker"
    }:
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)

    kind = value.get("kind")
    width = value.get("width", 0)
    height = value.get("height", 0)
    duration = value.get("duration_ms", 0)
    if (kind not in ("regular", "animation", "sticker", "file", "voice", "music", "video_note")
            or any(type(number) is not int or number < 0 for number in (width, height, duration))
            or bool(width) != bool(height)
            or width * height > 64 * 1024 * 1024
            or duration > 9_007_199_254_740_991):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)

    result = {"kind": kind, "width": width, "height": height, "duration_ms": duration}
    if kind == "sticker":
        if not width or width * height > 2560 * 2560:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        result["sticker"] = _validate_sticker(value.get("sticker"), mime_type)
    elif "sticker" in value or (kind == "animation" and mime_type not in ("image/gif", "video/mp4")):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    if kind in ("voice", "music") and (not mime_type.startswith("audio/") or width):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    if kind == "video_note" and (mime_type != "video/mp4" or width != height):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    return result


def _validate_sticker(value: Any, mime_type: str) -> dict:
    if not isinstance(value, dict) or value.keys() - {
        "format", "set_kind", "alt", "set_id", "premium", "text_color"
    }:
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    sticker_format = value.get("format")
    set_kind = value.get("set_kind")
    alt = value.get("alt", "")
    set_id = value.get("set_id", "")
    premium = value.get("premium", False)
    text_color = value.get("text_color", False)
    if (not isinstance(sticker_format, str) or _STICKER_MIME.get(sticker_format) != mime_type
            or set_kind not in ("regular", "masks", "custom_emoji")
            or not _valid_utf8(alt, 4096) or not _valid_utf8(set_id, 512)
            or type(premium) is not bool or type(text_color) is not bool
            or (text_color and set_kind != "custom_emoji")):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    return {"format": sticker_format, "set_kind": set_kind, "alt": alt, "set_id": set_id,
            "premium": premium, "text_color": text_color}


def _valid_utf8(value: Any, byte_limit: int) -> bool:
    if not isinstance(value, str) or "\x00" in value:
        return False
    try:
        return len(value.encode("utf-8")) <= byte_limit
    except UnicodeEncodeError:
        return False
