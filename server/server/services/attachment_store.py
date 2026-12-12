from __future__ import annotations

import base64
import hashlib
import os
import re
import tempfile
from collections.abc import Iterator
from pathlib import Path


def message_attachment_ids(message: dict) -> Iterator[str]:
    if attachment_id := message.get("attachment_id"):
        yield attachment_id
    yield from poll_attachment_ids(message)


def poll_attachment_ids(message: dict) -> Iterator[str]:
    if isinstance(poll := message.get("poll"), dict):
        yield from (attachment_id for attachment_id in poll.get("option_photo_ids", ()) if attachment_id)
        if explanation := poll.get("explanation_photo_id"):
            yield explanation


class AttachmentBlobStore:
    """Filesystem-backed attachment content store.

    The control plane still accepts/returns base64 for now, but durable runtime
    state stores only metadata plus a blob key. This boundary is intentionally
    small so it can later be replaced by object storage without changing
    ChatService's validation or protocol handling.
    """

    _SAFE_KEY = re.compile(r"^[A-Za-z0-9_.-]+$")

    def __init__(self, root_dir: str | Path | None) -> None:
        self._root_dir = Path(root_dir).resolve() if root_dir else None

    @property
    def enabled(self) -> bool:
        return self._root_dir is not None

    def put(self, attachment_id: str, content: bytes) -> str:
        if self._root_dir is None:
            return ""
        key = f"{attachment_id}.bin"
        self._validate_key(key)
        self._root_dir.mkdir(parents=True, exist_ok=True)
        temporary_path = None
        try:
            with tempfile.NamedTemporaryFile(
                dir=self._root_dir, prefix=f".{attachment_id}.", suffix=".tmp", delete=False
            ) as stream:
                temporary_path = Path(stream.name)
                stream.write(content)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary_path, self._root_dir / key)
        finally:
            if temporary_path is not None:
                temporary_path.unlink(missing_ok=True)
        return key

    def get(self, key: str) -> bytes:
        self._validate_key(key)
        if self._root_dir is None:
            raise FileNotFoundError(key)
        path = (self._root_dir / key).resolve()
        if not path.is_relative_to(self._root_dir):
            raise FileNotFoundError(key)
        return path.read_bytes()

    def get_verified(self, key: str, content_b64: str, size_bytes: int, sha256: str) -> bytes:
        contents = self.get(key) if key else base64.b64decode(content_b64, validate=True)
        if len(contents) != size_bytes or hashlib.sha256(contents).hexdigest() != sha256:
            raise ValueError("Attachment content does not match its metadata.")
        return contents

    def get_range(self, key: str, offset: int, length: int) -> bytes:
        self._validate_key(key)
        if type(offset) is not int or offset < 0 or type(length) is not int or length < 0:
            raise ValueError("Invalid attachment byte range")
        if self._root_dir is None:
            raise FileNotFoundError(key)
        path = (self._root_dir / key).resolve()
        if not path.is_relative_to(self._root_dir):
            raise FileNotFoundError(key)
        with path.open("rb") as stream:
            stream.seek(offset)
            return stream.read(length)

    def read_range(self, *, key: str, content_b64: str, size_bytes: int,
                   offset: int, length: int) -> bytes:
        """Read bounded bytes; callers own authorization and whole-object integrity."""
        if (type(size_bytes) is not int or size_bytes < 0
                or type(offset) is not int or not 0 <= offset <= size_bytes
                or type(length) is not int or not 0 <= length <= size_bytes - offset
                or not isinstance(key, str) or not isinstance(content_b64, str)):
            raise ValueError("Invalid stored attachment byte range")
        if key:
            contents = self.get_range(key, offset, length)
        else:
            padding = 2 if content_b64.endswith("==") else 1 if content_b64.endswith("=") else 0
            if len(content_b64) % 4 or len(content_b64) // 4 * 3 - padding != size_bytes:
                raise ValueError("Invalid stored attachment size")
            first = offset // 3 * 4
            last = (offset + length + 2) // 3 * 4
            decoded = base64.b64decode(content_b64[first:last], validate=True)
            contents = decoded[offset % 3:offset % 3 + length]
        if len(contents) != length:
            raise ValueError("Incomplete stored attachment byte range")
        return contents

    def discard(self, key: str) -> None:
        if not key or self._root_dir is None:
            return
        self._validate_key(key)
        (self._root_dir / key).unlink(missing_ok=True)

    def _validate_key(self, key: str) -> None:
        if not key or not self._SAFE_KEY.match(key):
            raise FileNotFoundError(key)
