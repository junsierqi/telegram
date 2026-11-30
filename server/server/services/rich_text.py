from __future__ import annotations

from ..protocol import ErrorCode, ServiceError


def normalize_rich_text(text: str, layout: object, *, max_units: int, max_entries: int,
                        code: ErrorCode, error: str) -> dict:
    """Validate ranges against the same UTF-16 text shown by clients."""
    invalid = ServiceError(code, error)
    if not isinstance(text, str) or len(text) > max_units or not isinstance(layout, dict):
        raise invalid
    boundaries = {0}
    offset = 0
    for char in text:
        codepoint = ord(char)
        if codepoint == 0 or 0xD800 <= codepoint <= 0xDFFF:
            raise invalid
        offset += 1 + (codepoint > 0xFFFF)
        boundaries.add(offset)
    if offset > max_units:
        raise invalid

    normalized = {}
    tag_units = 0
    for name, position, label, fields in (
        ("spans", "offset", "tags", ("offset", "length", "tags")),
        ("blocks", "position", "tag", ("position", "length", "tag", "quote_id")),
    ):
        entries = layout.get(name, [])
        if not isinstance(entries, list) or len(entries) > max_entries:
            raise invalid
        validated = []
        for entry in entries:
            if not isinstance(entry, dict):
                raise invalid
            start, length, tag = entry.get(position), entry.get("length"), entry.get(label)
            if (type(start) is not int or type(length) is not int or length < (1 if name == "spans" else 0)
                    or start not in boundaries or start + length not in boundaries
                    or not isinstance(tag, str) or not 0 < len(tag) <= 2048
                    or any(ord(char) == 0 or 0xD800 <= ord(char) <= 0xDFFF for char in tag)):
                raise invalid
            if name == "blocks" and (type(entry.get("quote_id")) is not int
                                     or not 0 <= entry["quote_id"] <= 0x7fffffff):
                raise invalid
            tag_units += len(tag)
            if tag_units > 16_384:
                raise invalid
            validated.append({key: entry[key] for key in fields})
        normalized[name] = validated
    return normalized


def message_formatting(text: str, layout: object) -> dict | None:
    if layout is None:
        return None
    normalized = normalize_rich_text(text, layout, max_units=4096, max_entries=256,
                                    code=ErrorCode.INVALID_REGISTRATION_PAYLOAD,
                                    error="Invalid message formatting.")
    return normalized if normalized["spans"] or normalized["blocks"] else None


def notification_text(text: str, formatting: dict | None) -> str:
    if formatting and any("||" in span["tags"].split("\\") for span in formatting["spans"]):
        return "Spoiler"
    return text[:80]
