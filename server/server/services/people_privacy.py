from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState


_GROUP_KEYS = ("always_group_ids", "never_group_ids")


class PeoplePrivacy:
    def __init__(self, state: InMemoryState, key: str, conflict: ErrorCode, title: str,
                 *, default_audience: str = "everybody"):
        self._state = state
        self._key = key
        self._conflict = conflict
        self._title = title
        self._default_audience = default_audience

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            saved = self._state.account_settings.get(actor, {}).get(self._key, {})
            result = {
                "audience": saved.get("audience", self._default_audience),
                "always": list(saved.get("always", ())),
                "never": list(saved.get("never", ())),
                "revision": saved.get("revision", 0),
                **{key: list(saved.get(key, ())) for key in _GROUP_KEYS},
            }
            if self._key == "presence_privacy":
                result["hide_read_time"] = bool(saved.get("hide_read_time", False))
            if self._key == "profile_photo_privacy":
                result["public_avatar_attachment_id"] = saved.get("public_avatar_attachment_id", "")
            return result

    def update(self, actor: str, request: object, *, public_photo_id: str | None = None) -> tuple[dict, bool]:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, f"Choose a valid audience and exceptions for {self._title}.")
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

        with (
            self._state.account_settings_lock,
            self._state.persistence_guard(),
        ):
            current = self.get(actor)
            if revision != current["revision"]:
                raise ServiceError(self._conflict, f"The {self._title} settings changed on another device.")
            updated = {**current, "audience": audience, "always": sorted(always), "never": sorted(never)}
            for key in _GROUP_KEYS:
                groups = request.get(key, current[key])
                if (not isinstance(groups, list) or len(groups) > 100
                        or any(not isinstance(group, str) or (
                            group not in current[key] and not self._in_group(group, actor)) for group in groups)
                        or len(set(groups)) != len(groups)):
                    raise invalid
                updated[key] = sorted(groups)
            if set(updated[_GROUP_KEYS[0]]) & set(updated[_GROUP_KEYS[1]]):
                raise invalid
            if "hide_read_time" in request:
                if self._key != "presence_privacy" or type(request["hide_read_time"]) is not bool:
                    raise invalid
                updated["hide_read_time"] = request["hide_read_time"]
            if public_photo_id is not None:
                if self._key != "profile_photo_privacy":
                    raise invalid
                updated["public_avatar_attachment_id"] = public_photo_id
            if current == updated:
                return current, False
            updated["revision"] += 1
            previous = self._state.account_settings.get(actor)
            self._state.account_settings[actor] = {**(previous or {}), self._key: updated}
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.account_settings.pop(actor, None)
                else:
                    self._state.account_settings[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, f"The {self._title} settings could not be saved.") from None
            return updated, True

    def shares(self, owner: str, viewer: str) -> bool:
        rule = self.get(owner)
        if viewer in rule["never"]:
            return False
        if viewer in rule["always"]:
            return True
        if any(self._in_group(group, owner, viewer) for group in rule["never_group_ids"]):
            return False
        if rule["audience"] == "everybody" or any(
                self._in_group(group, owner, viewer) for group in rule["always_group_ids"]):
            return True
        if rule["audience"] == "contacts":
            with self._state.contacts_lock:
                return viewer in self._state.contacts.get(owner, ())
        return False

    def _in_group(self, group_id: str, *members: str) -> bool:
        group = self._state.conversations.get(group_id)
        return (group is not None and group.effective_peer_kind in ("group", "supergroup", "megagroup")
                and all(user in group.participant_user_ids for user in members))


class PresencePrivacy(PeoplePrivacy):
    def __init__(self, state: InMemoryState):
        super().__init__(state, "presence_privacy", ErrorCode.PRESENCE_PRIVACY_CONFLICT, "last seen privacy")

    def visible(self, owner: str, viewer: str) -> bool:
        if owner == viewer:
            return True
        if self.blocked_pair(owner, viewer) or not self.shares(owner, viewer):
            return False
        return self.shares(viewer, owner) or self._premium(viewer)

    def read_time_visible(self, owner: str, viewer: str) -> bool:
        if self.blocked_pair(owner, viewer):
            return False
        if self.get(owner)["hide_read_time"] and not self.shares(owner, viewer):
            return False
        return self._premium(viewer) or not self.get(viewer)["hide_read_time"] or self.shares(viewer, owner)

    def blocked_pair(self, first: str, second: str) -> bool:
        return any(entry.target_user_id == peer
                   for owner, peer in ((first, second), (second, first))
                   for entry in self._state.blocked_users.get(owner, ()))

    def _premium(self, user: str) -> bool:
        return bool(self._state.account_features.get(user, {}).get("premium"))
