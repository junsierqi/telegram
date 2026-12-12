from __future__ import annotations

import json
import re
import unicodedata
from collections.abc import Callable
from contextlib import AbstractContextManager
from uuid import uuid4

from ..protocol import ErrorCode, QuickReplyRequestPayload, ServiceError
from ..state import InMemoryState
from .rich_text import normalize_rich_text
from .quick_reply_media import MEDIA_FEATURE, QuickReplyMediaService, quick_reply_media_ids
from .sticker_library import StickerLibraryService


class QuickReplyService:
    def __init__(self, state: InMemoryState, stickers: StickerLibraryService,
                 media: QuickReplyMediaService, *,
                 mutation_guard: Callable[[], AbstractContextManager[None]]) -> None:
        self._state = state
        self._stickers = stickers
        self._media = media
        self._mutation_guard = mutation_guard

    def list(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            replies = features.get("quick_replies", {})
            return {
                "premium": bool(features.get("premium")),
                "shortcuts": [
                    {"id": identifier, "name": reply["name"], "count": len(reply["messages"])}
                    for identifier, reply in sorted(replies.items(), key=lambda entry: entry[1]["ordinal"])
                ],
            }

    def get(self, actor: str, identifier: str) -> dict:
        if not isinstance(identifier, str) or len(identifier) > 64:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut ID.")
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            reply = features.get("quick_replies", {}).get(identifier)
            if reply is None:
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND)
            return self._descriptor(identifier, reply, bool(features.get("premium")))

    def for_send(self, actor: str, identifier: str, revision: int, send_key: str) -> dict:
        if (type(revision) is not int or revision < 2 or not isinstance(send_key, str)
                or not re.fullmatch(r"[0-9a-f]{32}", send_key)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut send request.")
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            reply = self.get(actor, identifier)
            if not reply["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Sending quick replies requires Premium.")
            if reply["revision"] != revision:
                raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "The shortcut was changed on another device.")
            return {**reply, "messages": self._messages_with_content(actor, reply["messages"])}

    def for_automation(self, actor: str, identifier: str) -> list[dict]:
        # The selecting rule holds this lock while checking its captured revisions.
        with self._state.account_settings_lock:
            return self._messages_with_content(actor, self.get(actor, identifier)["messages"])

    def _messages_with_content(self, actor: str, messages: list[dict]) -> list[dict]:
        result = []
        for message in messages:
            if message.get("sticker"):
                fetched = self._stickers.fetch_template(actor, message["sticker"]["id"])
                result.append({**message, "sticker_content_b64": fetched.content_b64})
            elif message.get("gif"):
                fetched = self._media.fetch(actor, message["gif"]["attachment_id"])
                if fetched is None:
                    raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT)
                result.append({**message, "gif_content_b64": fetched.content_b64})
            else:
                result.append(message)
        return result

    def update(self, actor: str, request: QuickReplyRequestPayload) -> dict:
        operation, identifier = request.operation, request.id
        if (not isinstance(operation, str) or not isinstance(identifier, str) or len(identifier) > 64
                or type(request.revision) is not int or not isinstance(request.message_id, str)
                or len(request.message_id) > 64):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut operation.")
        with (self._state.gif_libraries_lock, self._state.sticker_libraries_lock,
              self._mutation_guard()):
            previous = self._state.account_features.get(actor, {})
            if not previous.get("premium"):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Quick replies require Premium.")
            replies = dict(previous.get("quick_replies", {}))
            prepared_media = None
            if operation in ("create", "rename"):
                name = self._name(request.name)
                match = next((key for key, item in replies.items() if item["name"] == name), None)
                if match is not None and (operation == "create" or match != identifier):
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "This shortcut name already exists.")

            if operation == "create":
                if (request.revision != 1 or identifier in replies
                        or not re.fullmatch(r"local:[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", identifier)):
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "Open the shortcut again before editing.")
                if len(replies) >= 100:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "You can save up to 100 shortcuts.")
                message, prepared_media = self._message(actor, request, uuid4().hex)
                ordinal = max((item["ordinal"] for item in replies.values()), default=0) + 1
                reply = {"name": name, "revision": 2, "messages": [message], "ordinal": ordinal}
                replies[identifier] = reply
            else:
                current = replies.get(identifier)
                if current is None:
                    raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND)
                if current["revision"] != request.revision:
                    raise ServiceError(ErrorCode.QUICK_REPLY_CONFLICT, "The shortcut was changed on another device.")
                if operation == "delete":
                    del replies[identifier]
                    reply = {"name": current["name"], "revision": request.revision + 1, "messages": [], "deleted": True}
                elif operation == "rename":
                    reply = {**current, "name": name, "revision": request.revision + 1}
                    replies[identifier] = reply
                else:
                    messages, prepared_media = self._edit_messages(actor, current["messages"], request)
                    reply = {**current, "messages": messages, "revision": request.revision + 1}
                    if messages:
                        replies[identifier] = reply
                    else:
                        del replies[identifier]
                        reply["deleted"] = True

            features = {**previous, "quick_replies": replies}
            assets = dict(previous.get(MEDIA_FEATURE, {}))
            published = self._media.publish(prepared_media) if prepared_media else None
            if published:
                assets[published["id"]] = published
            retained = quick_reply_media_ids(features)
            retired = [asset for identifier, asset in assets.items() if identifier not in retained]
            assets = {identifier: asset for identifier, asset in assets.items() if identifier in retained}
            if assets:
                features[MEDIA_FEATURE] = assets
            else:
                features.pop(MEDIA_FEATURE, None)
            self._state.account_features[actor] = features
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.account_features[actor] = previous
                if published:
                    self._media.discard([published])
                raise ServiceError(ErrorCode.UNKNOWN, "The shortcut could not be saved.") from None
            self._media.discard(retired)
            return self._descriptor(identifier, reply, True)

    @staticmethod
    def _descriptor(identifier: str, reply: dict, premium: bool) -> dict:
        return {"id": identifier, "name": reply["name"], "revision": reply["revision"],
                "messages": reply["messages"], "premium": premium, "deleted": reply.get("deleted", False)}

    @staticmethod
    def _name(value: object) -> str:
        if isinstance(value, str):
            name = value.strip()
            if 0 < len(name) <= 32 and all(
                ord(char) <= 0xFFFF and (
                    unicodedata.category(char)[0] in "LN" or char in "_\u200c\u00b7"
                    or 0x0D80 <= ord(char) <= 0x0DFF)
                for char in name
            ):
                return name
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a valid shortcut name of up to 32 characters.")

    def _edit_messages(self, actor: str, current: list[dict],
                       request: QuickReplyRequestPayload) -> tuple[list[dict], dict | None]:
        operation = request.operation
        if operation not in ("append", "edit", "remove", "remove_many"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut operation.")
        if operation in ("remove", "remove_many"):
            ids = [request.message_id] if operation == "remove" else request.message_ids
            if (not isinstance(ids, list) or not 0 < len(ids) <= 20
                    or any(not isinstance(identifier, str) or len(identifier) > 64 for identifier in ids)):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid shortcut message selection.")
            selected = set(ids)
            if not selected.issubset(item["id"] for item in current):
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND, "Shortcut message not found.")
            return [item for item in current if item["id"] not in selected], None

        messages = list(current)
        if operation == "append":
            if len(messages) >= 20:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "A shortcut can contain up to 20 messages.")
            index = len(messages)
            identifier = uuid4().hex
        else:
            identifier = request.message_id
            index = next((i for i, item in enumerate(messages) if item["id"] == identifier), None)
            if index is None:
                raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND, "Shortcut message not found.")
        message, prepared_media = self._message(actor, request, identifier)
        if operation == "append":
            messages.append(message)
        else:
            messages[index] = message
        if len(json.dumps(messages, ensure_ascii=False).encode("utf-8")) > 256_000:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "The shortcut is too large.")
        return messages, prepared_media

    def _message(self, actor: str, request: QuickReplyRequestPayload,
                 identifier: str) -> tuple[dict, dict | None]:
        text = request.text
        if (not isinstance(request.sticker_id, str) or not isinstance(request.gif_id, str)
                or (request.sticker_id and request.gif_id)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose one valid media item.")
        if request.sticker_id:
            if text != "" or request.formatting not in (None, {}, {"spans": [], "blocks": []}):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Stickers cannot have a caption.")
            sticker = self._stickers.resolve_item(actor, request.sticker_id)
            if sticker["document_media"]["sticker"]["set_kind"] != "regular":
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a regular sticker.")
            return ({"id": identifier, "text": "", "formatting": {"spans": [], "blocks": []},
                     "sticker": sticker}, None)
        if request.gif_id:
            formatting = normalize_rich_text(
                text, {} if request.formatting is None else request.formatting,
                max_units=1024, max_entries=256, code=ErrorCode.INVALID_INPUT_PAYLOAD,
                error="Invalid GIF caption formatting.",
            )
            gif, prepared_media = self._media.prepare(actor, request.gif_id)
            return ({"id": identifier, "text": text, "formatting": formatting, "gif": gif}, prepared_media)
        if not isinstance(text, str) or not text.strip():
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Enter a message.")
        formatting = normalize_rich_text(
            text, {} if request.formatting is None else request.formatting,
            max_units=4096, max_entries=256, code=ErrorCode.INVALID_INPUT_PAYLOAD,
            error="Invalid shortcut message formatting.",
        )
        return {"id": identifier, "text": text, "formatting": formatting}, None
