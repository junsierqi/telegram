from __future__ import annotations

from typing import TYPE_CHECKING

from ..business_bot_runtime import TEXT_EXECUTION_PERMISSIONS, bot_runtime
from ..protocol import BusinessBotChatUpdateRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState
from .business_bots import BUSINESS_BOT_CHATS_FEATURE, MAX_REVISION, BusinessBotsService

if TYPE_CHECKING:
    from .chat import ChatService


class BusinessBotChatsService:
    """Owner access controls only. No delegated action or chat membership grant."""

    def __init__(self, state: InMemoryState, bots: BusinessBotsService, chat: ChatService) -> None:
        self._state = state
        self._bots = bots
        self._chat = chat

    def _peer(self, actor: str, conversation_id: object) -> tuple[str, bool]:
        if (not isinstance(conversation_id, str) or not conversation_id
                or len(conversation_id) > 256 or any(ord(char) < 32 for char in conversation_id)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        conversation = self._state.conversations.get(conversation_id)
        if conversation is None or actor not in conversation.participant_user_ids:
            raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
        peers = [peer for peer in conversation.participant_user_ids if peer != actor]
        if (conversation.effective_peer_kind != "user" or len(conversation.participant_user_ids) != 2
                or len(peers) != 1 or peers[0] not in self._state.users
                or self._bots.registered_user(actor) or self._bots.registered_user(peers[0])):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Choose an ordinary private chat.")
        hidden = self._chat.hidden_message_ids(conversation_id, actor)
        existing = any(not item.get("scheduled") and item["message_id"] not in hidden
                       for item in conversation.messages)
        return peers[0], existing

    def _pauses(self, actor: str, bot_id: str) -> tuple[list[str], int]:
        stored = self._state.account_features.get(actor, {}).get(BUSINESS_BOT_CHATS_FEATURE)
        if stored is None:
            return [], 0
        if (not isinstance(stored, dict) or set(stored) != {"bot_id", "revision", "paused_users"}
                or not isinstance(stored["bot_id"], str)
                or type(stored["revision"]) is not int or not 0 <= stored["revision"] <= MAX_REVISION
                or not isinstance(stored["paused_users"], list)
                or any(not isinstance(peer, str) or peer == actor or peer not in self._state.users
                       for peer in stored["paused_users"])
                or stored["paused_users"] != sorted(set(stored["paused_users"]))):
            raise ServiceError(ErrorCode.UNKNOWN, "Stored bot chat controls are invalid.")
        if stored["bot_id"] != bot_id:
            raise ServiceError(ErrorCode.UNKNOWN, "Bot chat controls do not match the connection.")
        return list(stored["paused_users"]), stored["revision"]

    def pause_revision(self, actor: str, bot_id: str) -> int:
        return self._pauses(actor, bot_id)[1]

    def existing_users(self, actor: str) -> list[str]:
        with self._chat.message_mutation():
            peers = set()
            for identifier in self._state.conversations:
                try:
                    peer, existing = self._peer(actor, identifier)
                except ServiceError:
                    continue
                if existing:
                    peers.add(peer)
            return sorted(peers)

    def get(self, actor: str, conversation_id: str) -> dict:
        with self._chat.message_mutation():
            peer, existing = self._peer(actor, conversation_id)
            settings = self._bots.get(actor)
            configuration = settings["configuration"]
            paused_users, pause_revision = self._pauses(actor, configuration["bot_id"])
            if settings["execution_available"]:
                runtime = bot_runtime(self._state.account_features.get(actor, {}),
                                      configuration["bot_id"], settings["revision"])
                if runtime is not None:
                    existing = peer in runtime["existing_users"]
            categories = {"contacts" if peer in self._state.contacts.get(actor, ()) else "non_contacts",
                          "existing_chats" if existing else "new_chats"}
            recipients = configuration["recipients"]
            excluded = (peer in recipients["exclude_users"]
                        or bool(categories.intersection(recipients["exclude_types"])))
            eligible = bool(configuration["bot_id"]) and not excluded and bool(
                recipients["all_except"] or peer in recipients["include_users"]
                or categories.intersection(recipients["include_types"]))
            paused = eligible and peer in paused_users
            execution = (settings["execution_permissions"] & TEXT_EXECUTION_PERMISSIONS
                         if eligible and not paused else 0)
            if execution & 2 and not self._chat.business_reply_recent(conversation_id, actor, peer):
                execution &= ~2
            if execution & 4 and not self._chat.business_chat_recent(conversation_id, actor):
                execution &= ~4
            return {
                "user_id": actor, "conversation_id": conversation_id, "peer_user_id": peer,
                "configuration_revision": settings["revision"], "pause_revision": pause_revision,
                "bot_id": configuration["bot_id"], "current_bot": settings["current_bot"],
                "eligible": eligible, "paused": paused,
                "can_pause": eligible and bool(configuration["permissions"] & 2 or paused),
                "can_remove": eligible, "execution_available": bool(execution),
                "execution_permissions": execution,
                "execution_reconnect_required": settings["execution_reconnect_required"],
                "pending_execution_permissions": settings["pending_execution_permissions"] & 28,
            }

    def update(self, actor: str, request: BusinessBotChatUpdateRequestPayload) -> tuple[dict, bool]:
        with self._chat.message_mutation():
            current = self.get(actor, request.conversation_id)
            if (request.action not in ("pause", "resume", "remove")
                    or any(type(value) is not int or not 0 <= value <= MAX_REVISION
                           for value in (request.configuration_revision, request.pause_revision))):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            if (request.configuration_revision != current["configuration_revision"]
                    or request.pause_revision != current["pause_revision"]):
                raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT, "Bot chat controls changed on another device.")
            if not current["bot_id"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "No bot is connected.")
            peer = current["peer_user_id"]
            if request.action == "remove":
                # The canonical update clears this peer's pause in the same guarded save.
                _, changed = self._bots.revoke_peer(actor, peer, request.configuration_revision)
                return self.get(actor, request.conversation_id), changed
            if not current["eligible"] or not current["can_pause"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            desired = request.action == "pause"
            if current["paused"] == desired:
                return current, False
            paused_users, revision = self._pauses(actor, current["bot_id"])
            if revision >= MAX_REVISION:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Bot chat revision limit reached.")
            selected = set(paused_users)
            if desired:
                selected.add(peer)
            else:
                selected.discard(peer)
            previous = self._state.account_features.get(actor, {})
            self._state.account_features[actor] = {
                **previous, BUSINESS_BOT_CHATS_FEATURE: {
                    "bot_id": current["bot_id"], "revision": revision + 1,
                    "paused_users": sorted(selected),
                },
            }
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.account_features[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "The bot chat controls could not be saved.") from None
            return self.get(actor, request.conversation_id), True
