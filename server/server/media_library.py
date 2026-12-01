from __future__ import annotations

from dataclasses import dataclass, field


@dataclass(slots=True)
class SavedGifRecord:
    gif_id: str
    source_attachment_id: str
    filename: str
    mime_type: str
    size_bytes: int
    document_media: dict[str, object]
    saved_at_ms: int
    sha256: str
    caption: str = ""
    content_b64: str = ""
    storage_key: str = ""


@dataclass(slots=True)
class GifLibraryRecord:
    revision: int = 1
    items: list[SavedGifRecord] = field(default_factory=list)
