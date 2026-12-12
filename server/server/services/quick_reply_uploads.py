from __future__ import annotations

from copy import deepcopy

from ..protocol import ErrorCode, QuickReplyPhotoUploadInitRequestPayload, QuickReplyRequestPayload, ServiceError
from .attachment_uploads import AttachmentUploads, BufferedUpload
from .quick_replies import QuickReplyService
from .quick_reply_media import QuickReplyMediaService


class _PhotoUpload(BufferedUpload):
    __slots__ = ("request", "filename")

    def __init__(self, actor: str, request_id: str, request: QuickReplyRequestPayload,
                 filename: str, size_bytes: int) -> None:
        super().__init__(actor, request_id, "quick_reply_photo", size_bytes)
        self.request = deepcopy(request)
        self.filename = filename


class QuickReplyUploads:
    def __init__(self, uploads: AttachmentUploads, replies: QuickReplyService) -> None:
        self._uploads = uploads
        self._replies = replies

    def init(self, actor: str, request: QuickReplyPhotoUploadInitRequestPayload) -> tuple[str, int]:
        QuickReplyMediaService.validate_photo_metadata(
            request.filename, request.mime_type, request.total_size_bytes,
        )
        mutation = self._replies.prepare_photo_upload(actor, request.mutation, request.request_id)
        return self._uploads.create(_PhotoUpload(
            actor, request.request_id, mutation, request.filename, request.total_size_bytes,
        ))

    def complete(self, actor: str, upload_id: str, request_id: str) -> dict:
        with self._uploads.completing(upload_id, actor, request_id, purpose="quick_reply_photo") as session:
            assert isinstance(session, _PhotoUpload)
            if len(session.buffer) != session.total_size_bytes:
                raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
            return self._replies.complete_photo_upload(
                actor, session.request, request_id, session.filename, bytes(session.buffer),
            )
