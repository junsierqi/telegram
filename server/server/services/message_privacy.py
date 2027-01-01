from ..protocol import ErrorCode, ServiceError
from ..state import ConversationRecord, InMemoryState


class MessagePrivacy:
    def __init__(self, state: InMemoryState):
        self._state = state

    def get(self, owner: str) -> dict:
        with self._state.account_settings_lock:
            saved = self._state.account_settings.get(owner, {}).get("message_privacy", {})
            return {"audience": saved.get("audience", "everybody"), "revision": saved.get("revision", 0),
                    "premium": self._premium(owner)}

    def update(self, owner: str, request: object) -> tuple[dict, bool]:
        if not isinstance(request, dict) or type(request.get("revision")) is not int or request["revision"] < 0:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        audience = request.get("audience")
        if audience not in ("everybody", "contacts_or_premium"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            current = self.get(owner)
            if current["revision"] != request["revision"]:
                raise ServiceError(ErrorCode.MESSAGE_PRIVACY_CONFLICT, "Message privacy changed on another device.")
            if audience == current["audience"]:
                return current, False
            if audience == "contacts_or_premium" and not current["premium"]:
                raise ServiceError(ErrorCode.MESSAGE_PRIVACY_PREMIUM_REQUIRED, "Premium is required to restrict new private messages.")
            saved = {"audience": audience, "revision": current["revision"] + 1}
            previous = self._state.account_settings.get(owner)
            self._state.account_settings[owner] = {**(previous or {}), "message_privacy": saved}
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.account_settings.pop(owner, None)
                else:
                    self._state.account_settings[owner] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Message privacy could not be saved.") from None
            return {**saved, "premium": current["premium"]}, True

    def require_delivery(self, conversation: ConversationRecord, sender: str) -> None:
        if conversation.effective_peer_kind != "user" or len(conversation.participant_user_ids) != 2:
            return
        recipient = next(peer for peer in conversation.participant_user_ids if peer != sender)
        if self.get(recipient)["audience"] == "everybody" or self._premium(sender):
            return
        with self._state.contacts_lock:
            if sender in self._state.contacts.get(recipient, ()):
                return
        if any(message["sender_user_id"] == recipient and not message.get("scheduled")
               for message in conversation.messages):
            return
        raise ServiceError(ErrorCode.MESSAGES_RESTRICTED, "This person limits new messages to their contacts and Premium accounts.")

    def _premium(self, actor: str) -> bool:
        return bool(self._state.account_features.get(actor, {}).get("premium"))
