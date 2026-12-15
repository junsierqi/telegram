from __future__ import annotations

from copy import deepcopy

from ..protocol import (
    ErrorCode, QuickReplyFileUploadInitRequestPayload, QuickReplyMediaUploadInitRequestPayload,
    QuickReplyPhotoUploadInitRequestPayload, QuickReplyVoiceUploadInitRequestPayload,
    QuickReplyVideoNoteUploadInitRequestPayload, QuickReplyRequestPayload, ServiceError,
    QuickReplyPhotoBatchUploadInitRequestPayload, QuickReplyPhotoAlbumUploadInitRequestPayload,
)
from .attachment_uploads import AttachmentUploads, BufferedUpload
from .quick_replies import PhotoBatchPart, QuickReplyService
from .quick_reply_media import QuickReplyMediaService


class _MediaUpload(BufferedUpload):
    __slots__ = ("request", "filename", "mime_type")

    def __init__(self, actor: str, request_id: str, request: QuickReplyRequestPayload,
                 filename: str, mime_type: str, size_bytes: int, kind: str) -> None:
        super().__init__(actor, request_id, "quick_reply_" + kind, size_bytes)
        self.request = deepcopy(request)
        self.filename = filename
        self.mime_type = mime_type


class _PhotoBatchUpload(BufferedUpload):
    __slots__ = ("request", "parts")

    def __init__(self, actor: str, request_id: str, request: QuickReplyRequestPayload,
                 parts: tuple[PhotoBatchPart, ...], *, album: bool = False) -> None:
        super().__init__(actor, request_id, "quick_reply_photo_album" if album else "quick_reply_photo_batch",
                         sum(part.size_bytes for part in parts))
        self.request = deepcopy(request)
        self.parts = deepcopy(parts)


class QuickReplyUploads:
    def __init__(self, uploads: AttachmentUploads, replies: QuickReplyService) -> None:
        self._uploads = uploads
        self._replies = replies

    def init_photo_album(self, actor: str,
                         request: QuickReplyPhotoAlbumUploadInitRequestPayload) -> tuple[str, int]:
        mutation, parts = self._replies.prepare_photo_album_upload(
            actor, request.mutation, request.request_id, request.files,
        )
        return self._uploads.create(_PhotoBatchUpload(actor, request.request_id, mutation, parts, album=True))

    def complete_photo_album(self, actor: str, upload_id: str, request_id: str) -> dict:
        with self._uploads.completing(
            upload_id, actor, request_id, purpose="quick_reply_photo_album",
        ) as session:
            assert isinstance(session, _PhotoBatchUpload)
            if len(session.buffer) != session.total_size_bytes:
                raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
            return self._replies.complete_photo_album_upload(
                actor, session.request, request_id, session.parts, bytes(session.buffer),
            )

    def init_photo_batch(self, actor: str,
                         request: QuickReplyPhotoBatchUploadInitRequestPayload) -> tuple[str, int]:
        mutation, parts = self._replies.prepare_photo_batch_upload(
            actor, request.mutation, request.request_id, request.files,
        )
        return self._uploads.create(_PhotoBatchUpload(actor, request.request_id, mutation, parts))

    def complete_photo_batch(self, actor: str, upload_id: str, request_id: str) -> dict:
        with self._uploads.completing(
            upload_id, actor, request_id, purpose="quick_reply_photo_batch",
        ) as session:
            assert isinstance(session, _PhotoBatchUpload)
            if len(session.buffer) != session.total_size_bytes:
                raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
            return self._replies.complete_photo_batch_upload(
                actor, session.request, request_id, session.parts, bytes(session.buffer),
            )

    def init(self, actor: str, request: QuickReplyPhotoUploadInitRequestPayload) -> tuple[str, int]:
        return self._init(actor, request, "photo")

    def init_file(self, actor: str, request: QuickReplyFileUploadInitRequestPayload) -> tuple[str, int]:
        return self._init(actor, request, "file")

    def init_voice(self, actor: str, request: QuickReplyVoiceUploadInitRequestPayload) -> tuple[str, int]:
        return self._init(actor, request, "voice")

    def init_video_note(self, actor: str, request: QuickReplyVideoNoteUploadInitRequestPayload) -> tuple[str, int]:
        return self._init(actor, request, "video_note")

    def _init(self, actor: str, request: QuickReplyMediaUploadInitRequestPayload,
              kind: str) -> tuple[str, int]:
        validate = {
            "photo": QuickReplyMediaService.validate_photo_metadata,
            "file": QuickReplyMediaService.validate_file_metadata,
            "voice": QuickReplyMediaService.validate_voice_metadata,
            "video_note": QuickReplyMediaService.validate_video_note_metadata,
        }[kind]
        validate(
            request.filename, request.mime_type, request.total_size_bytes,
        )
        prepare = (self._replies.prepare_photo_upload if kind == "photo"
                   else self._replies.prepare_media_upload)
        mutation = prepare(actor, request.mutation, request.request_id)
        if kind in ("voice", "video_note") and (mutation.text or mutation.formatting != {"spans": [], "blocks": []}):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Recordings cannot have a caption.")
        return self._uploads.create(_MediaUpload(
            actor, request.request_id, mutation, request.filename, request.mime_type,
            request.total_size_bytes, kind,
        ))

    def complete(self, actor: str, upload_id: str, request_id: str) -> dict:
        return self._complete(actor, upload_id, request_id, "photo")

    def complete_file(self, actor: str, upload_id: str, request_id: str) -> dict:
        return self._complete(actor, upload_id, request_id, "file")

    def complete_voice(self, actor: str, upload_id: str, request_id: str) -> dict:
        return self._complete(actor, upload_id, request_id, "voice")

    def complete_video_note(self, actor: str, upload_id: str, request_id: str) -> dict:
        return self._complete(actor, upload_id, request_id, "video_note")

    def _complete(self, actor: str, upload_id: str, request_id: str, kind: str) -> dict:
        with self._uploads.completing(upload_id, actor, request_id, purpose="quick_reply_" + kind) as session:
            assert isinstance(session, _MediaUpload)
            if len(session.buffer) != session.total_size_bytes:
                raise ServiceError(ErrorCode.UPLOAD_SIZE_MISMATCH)
            complete = (self._replies.complete_photo_upload if kind == "photo"
                        else self._replies.complete_media_upload)
            options = {} if kind == "photo" else {"kind": kind, "mime_type": session.mime_type}
            return complete(
                actor, session.request, request_id, session.filename, bytes(session.buffer),
                **options,
            )
