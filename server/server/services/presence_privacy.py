from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


class PresencePrivacy:
    def __init__(self, state: InMemoryState):
        self._state = state

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            saved = self._state.account_settings.get(actor, {}).get("presence_privacy", {})
            return {
                "audience": saved.get("audience", "everybody"),
                "always": list(saved.get("always", ())),
                "never": list(saved.get("never", ())),
                "revision": saved.get("revision", 0),
            }

    def update(self, actor: str, request: object) -> tuple[dict, bool]:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose who can see your last seen time.")
        if not isinstance(request, dict):
            raise invalid
        revision, audience = request.get("revision"), request.get("audience")
        always, never = request.get("always", []), request.get("never", [])
        if type(revision) is not int or revision < 0 or audience not in ("everybody", "contacts", "nobody"):
            raise invalid
        if any(not isinstance(group, list) or len(group) > 100
               or any(not isinstance(peer, str) or peer == actor or peer not in self._state.users for peer in group)
               for group in (always, never)):
            raise invalid
        if len(set(always) | set(never)) != len(always) + len(never):
            raise invalid

        with self._state.account_settings_lock:
            current = self.get(actor)
            if revision != current["revision"]:
                raise ServiceError(ErrorCode.PRESENCE_PRIVACY_CONFLICT, "Last seen privacy changed on another device.")
            updated = {"audience": audience, "always": sorted(always), "never": sorted(never), "revision": revision}
            if current == updated:
                return current, False
            updated["revision"] += 1
            previous = self._state.account_settings.get(actor)
            self._state.account_settings[actor] = {**(previous or {}), "presence_privacy": updated}
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.account_settings.pop(actor, None)
                else:
                    self._state.account_settings[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Last seen privacy could not be saved.") from None
            return updated, True

    def visible(self, owner: str, viewer: str) -> bool:
        if owner == viewer:
            return True
        if any(entry.target_user_id == viewer for entry in self._state.blocked_users.get(owner, ())):
            return False
        if any(entry.target_user_id == owner for entry in self._state.blocked_users.get(viewer, ())):
            return False
        if not self._shares(owner, viewer):
            return False
        return self._shares(viewer, owner) or bool(self._state.account_features.get(viewer, {}).get("premium"))

    def _shares(self, owner: str, viewer: str) -> bool:
        rule = self.get(owner)
        if viewer in rule["never"]:
            return False
        if viewer in rule["always"] or rule["audience"] == "everybody":
            return True
        if rule["audience"] == "contacts":
            with self._state.contacts_lock:
                return viewer in self._state.contacts.get(owner, ())
        return False
