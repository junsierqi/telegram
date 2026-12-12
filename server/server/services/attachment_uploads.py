from __future__ import annotations

import base64
import binascii
import secrets
import threading
import time
from collections.abc import Iterator
from contextlib import contextmanager

from ..protocol import ErrorCode, ServiceError


DEFAULT_CHUNK_SIZE_BYTES = 1_048_576
MAX_CHUNKED_UPLOAD_BYTES = 64 * 1_048_576
MAX_ACTIVE_UPLOADS_PER_USER = 8
# Completing buffers retain their quota until destination persistence finishes.
MAX_ACTIVE_UPLOADS_TOTAL = 256
UPLOAD_IDLE_TIMEOUT_SECONDS = 15 * 60


class BufferedUpload:
    """Bounded, ephemeral bytes; the destination owns authorization and commit."""

    __slots__ = (
        "upload_id", "user_id", "request_id", "purpose", "total_size_bytes",
        "next_sequence", "buffer", "last_activity_seconds", "completing",
    )

    def __init__(self, user_id: str, request_id: str, purpose: str, total_size_bytes: int) -> None:
        self.upload_id = ""
        self.user_id = user_id
        self.request_id = request_id
        self.purpose = purpose
        self.total_size_bytes = total_size_bytes
        self.next_sequence = 0
        self.buffer = bytearray()
        self.last_activity_seconds = 0.0
        self.completing = False


class AttachmentUploads:
    def __init__(self) -> None:
        self.sessions: dict[str, BufferedUpload] = {}
        self._counter = 0
        self._lock = threading.RLock()

    @staticmethod
    def now_seconds() -> float:
        return time.monotonic()

    def create(self, session: BufferedUpload, *, now_seconds: float | None = None) -> tuple[str, int]:
        if type(session.total_size_bytes) is not int or session.total_size_bytes <= 0:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if session.total_size_bytes > MAX_CHUNKED_UPLOAD_BYTES:
            raise ServiceError(ErrorCode.UPLOAD_TOO_LARGE)
        now = self.now_seconds() if now_seconds is None else now_seconds
        with self._lock:
            for identifier, previous in list(self.sessions.items()):
                if (not previous.completing
                        and now - previous.last_activity_seconds >= UPLOAD_IDLE_TIMEOUT_SECONDS):
                    self.sessions.pop(identifier, None)
            if len(self.sessions) >= MAX_ACTIVE_UPLOADS_TOTAL:
                raise ServiceError(ErrorCode.UPLOAD_LIMIT_REACHED)
            if sum(item.user_id == session.user_id for item in self.sessions.values()) >= MAX_ACTIVE_UPLOADS_PER_USER:
                raise ServiceError(ErrorCode.UPLOAD_LIMIT_REACHED)
            self._counter += 1
            session.upload_id = "upl_" + secrets.token_hex(16) if session.request_id else f"upl_{self._counter}"
            session.last_activity_seconds = now
            self.sessions[session.upload_id] = session
            return session.upload_id, DEFAULT_CHUNK_SIZE_BYTES

    def _owned(self, upload_id: str, user_id: str, request_id: str,
               purpose: str | None, now: float) -> BufferedUpload:
        if not isinstance(upload_id, str) or not isinstance(request_id, str):
            raise ServiceError(ErrorCode.UNKNOWN_UPLOAD)
        session = self.sessions.get(upload_id)
        if (session is None or session.user_id != user_id or session.request_id != request_id
                or (purpose is not None and session.purpose != purpose) or session.completing):
            raise ServiceError(ErrorCode.UNKNOWN_UPLOAD)
        # Crossed routes and foreign callers must not retire even expired bytes.
        if now - session.last_activity_seconds >= UPLOAD_IDLE_TIMEOUT_SECONDS:
            self.sessions.pop(upload_id, None)
            raise ServiceError(ErrorCode.UNKNOWN_UPLOAD)
        return session

    def owned(self, upload_id: str, user_id: str, request_id: str, *, purpose: str,
              now_seconds: float | None = None) -> BufferedUpload:
        with self._lock:
            return self._owned(upload_id, user_id, request_id, purpose,
                               self.now_seconds() if now_seconds is None else now_seconds)

    def accept(self, upload_id: str, user_id: str, request_id: str, sequence: int,
               content_b64: str, *, now_seconds: float | None = None) -> int:
        now = self.now_seconds() if now_seconds is None else now_seconds
        with self._lock:
            session = self._owned(upload_id, user_id, request_id, None, now)
            if type(sequence) is not int or sequence != session.next_sequence:
                raise ServiceError(ErrorCode.UPLOAD_CHUNK_OUT_OF_ORDER)
            if not isinstance(content_b64, str) or not content_b64:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            try:
                chunk = base64.b64decode(content_b64, validate=True)
            except (binascii.Error, ValueError) as error:
                raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD) from error
            if len(session.buffer) + len(chunk) > session.total_size_bytes:
                raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
            session.buffer.extend(chunk)
            session.next_sequence += 1
            session.last_activity_seconds = now
            return len(session.buffer)

    @contextmanager
    def completing(self, upload_id: str, user_id: str, request_id: str, *, purpose: str,
                   now_seconds: float | None = None) -> Iterator[BufferedUpload]:
        with self._lock:
            session = self._owned(upload_id, user_id, request_id, purpose,
                                  self.now_seconds() if now_seconds is None else now_seconds)
            session.completing = True
        try:
            # Keep quota until the destination releases its bytes. No registry
            # lock is held while destination guards or persistence are entered.
            yield session
        finally:
            self.discard(session)

    def discard(self, session: BufferedUpload) -> None:
        with self._lock:
            if self.sessions.get(session.upload_id) is session:
                self.sessions.pop(session.upload_id, None)

    def discard_user(self, user_id: str) -> None:
        with self._lock:
            for identifier, session in list(self.sessions.items()):
                if session.user_id == user_id:
                    self.sessions.pop(identifier, None)
