from __future__ import annotations


def png_dimensions(image: bytes) -> tuple[int, int] | None:
    """Read the existing bounded-photo PNG envelope; callers apply domain limits."""
    if (len(image) < 45 or not image.startswith(b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR")
            or not image.endswith(b"\x00\x00\x00\x00IEND\xaeB`\x82")):
        return None
    return int.from_bytes(image[16:20], "big"), int.from_bytes(image[20:24], "big")
