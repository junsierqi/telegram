"""Bounded actual decoding of short notification audio with no media URL access."""
from __future__ import annotations

import shutil
import subprocess

from ..notification_tones import NotificationToneLimits
from ..protocol import ErrorCode, ServiceError


class NotificationAudioDecoder:
    _FORMATS = {"audio/mpeg": "mp3", "audio/ogg": "ogg", "audio/wav": "wav"}
    _SAMPLE_RATE = 16000

    def __init__(self, executable: str = "", *, timeout_seconds: float = 5.0) -> None:
        self.executable = shutil.which(executable or "ffmpeg") or ""
        self.timeout_seconds = timeout_seconds

    @property
    def available(self) -> bool:
        return bool(self.executable)

    def duration_ms(self, content: bytes, mime_type: str, limits: NotificationToneLimits) -> int:
        if not self.available:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE)
        if not content or mime_type not in self._FORMATS:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        if len(content) > limits.max_size_bytes:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_TOO_BIG)
        # Decode just beyond the allowed duration. A longer stream still produces
        # enough samples to reject it, without allocating its complete PCM output.
        command = [
            self.executable, "-v", "error", "-xerror", "-nostdin",
            "-protocol_whitelist", "pipe", "-threads", "1",
            "-f", self._FORMATS[mime_type], "-i", "pipe:0",
            "-map", "0:a:0", "-vn", "-sn", "-dn", "-ac", "1",
            "-ar", str(self._SAMPLE_RATE), "-t", f"{(limits.max_duration_ms + 1) / 1000:.3f}",
            "-f", "s16le", "pipe:1",
        ]
        try:
            decoded = subprocess.run(
                command, input=content, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                timeout=self.timeout_seconds, check=False,
            )
        except (OSError, subprocess.TimeoutExpired):
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_UNAVAILABLE) from None
        if decoded.returncode or not decoded.stdout or len(decoded.stdout) % 2:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_INVALID)
        samples = len(decoded.stdout) // 2
        if samples * 1000 > limits.max_duration_ms * self._SAMPLE_RATE:
            raise ServiceError(ErrorCode.NOTIFICATION_TONE_TOO_LONG)
        return (samples * 1000 + self._SAMPLE_RATE - 1) // self._SAMPLE_RATE
