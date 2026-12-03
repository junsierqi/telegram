"""Owned notification tone metadata and service limits, independent of client UI."""
from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True, slots=True)
class NotificationToneLimits:
    max_size_bytes: int = 100 * 1024
    max_duration_ms: int = 5000
    max_saved_count: int = 100


@dataclass(slots=True)
class NotificationToneRecord:
    tone_id: str
    user_id: str
    file_name: str
    mime_type: str
    size_bytes: int
    duration_ms: int
    sha256: str
    storage_key: str
    created_at_ms: int

    def descriptor(self) -> dict:
        return {
            "tone_id": self.tone_id,
            "file_name": self.file_name,
            "mime_type": self.mime_type,
            "size_bytes": self.size_bytes,
            "duration_ms": self.duration_ms,
            "sha256": self.sha256,
            "created_at_ms": self.created_at_ms,
        }
