from __future__ import annotations

from collections.abc import Callable

from ..protocol import BusinessAutomationRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState
from .business_hours import BusinessHoursService


RECIPIENT_CATEGORIES = ("new_chats", "existing_chats", "contacts", "non_contacts")
INACTIVITY_DAYS = (7, 14, 21, 28)
MAX_TIMESTAMP_MS = 253_402_300_799_999
DAY_MS = 24 * 60 * 60 * 1000


class BusinessAutomationService:
    def __init__(self, state: InMemoryState, hours: BusinessHoursService, *,
                 template_messages: Callable[[str, str], list[dict]]):
        self._state = state
        self._hours = hours
        self._template_messages = template_messages

    def get(self, actor: str, kind: str) -> dict:
        if kind not in ("greeting", "away"):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose greeting or away messages.")
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            default = {
                "enabled": False, "template_id": "", "all_except": True, "include_types": [], "include_users": [],
                "exclude_types": [], "exclude_users": [],
            }
            if kind == "greeting":
                default["days"] = 7
            else:
                default.update(schedule="always", from_ms=0, until_ms=0, offline_only=False)
            current = features.get("business_automation", {}).get(kind, {})
            rule = {**default, **current.get("rule", {})}
            template = features.get("quick_replies", {}).get(rule["template_id"], {})
            return {
                "kind": kind, "revision": current.get("revision", 0), "rule": rule,
                "premium": bool(features.get("premium")), "template_available": bool(template.get("messages")),
            }

    def update(self, actor: str, request: BusinessAutomationRequestPayload) -> tuple[dict, bool]:
        with self._state.account_settings_lock, self._state.persistence_guard():
            current = self.get(actor, request.kind)
            if not current["premium"]:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Business automatic replies require Premium.")
            if type(request.revision) is not int or request.revision < 0:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            if request.revision != current["revision"]:
                raise ServiceError(ErrorCode.BUSINESS_AUTOMATION_CONFLICT, "This rule was changed on another device.")
            features = self._state.account_features[actor]
            rule = self._normalize(actor, request.kind, request.rule, features.get("quick_replies", {}))
            if rule == current["rule"]:
                return current, False
            automation = {**features.get("business_automation", {}), request.kind: {
                "revision": request.revision + 1, "rule": rule,
            }}
            self._state.account_features[actor] = {**features, "business_automation": automation}
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.account_features[actor] = features
                raise ServiceError(ErrorCode.UNKNOWN, "The automatic reply settings could not be saved.") from None
            return self.get(actor, request.kind), True

    def reply(self, owner: str, customer: str, history: list[dict], now_ms: int,
              *, is_online: Callable[[str], bool]) -> list[dict]:
        with self._state.account_settings_lock:
            if not self._state.account_features.get(owner, {}).get("premium"):
                return []
            rules = {kind: self.get(owner, kind) for kind in ("away", "greeting")}
            if not any(config["rule"]["enabled"] and config["template_available"] for config in rules.values()):
                return []
            templates = self._state.account_features[owner].get("quick_replies", {})
        with self._state.contacts_lock:
            contact = customer in self._state.contacts.get(owner, ())
        last_interaction = max((item.get("created_at_ms", 0) for item in history if not item.get("scheduled")), default=0)
        categories = {"contacts" if contact else "non_contacts", "existing_chats" if last_interaction else "new_chats"}
        for kind, config in rules.items():
            rule = config["rule"]
            if not rule["enabled"] or not config["template_available"]:
                continue
            if customer in rule["exclude_users"] or categories.intersection(rule["exclude_types"]):
                continue
            if not (rule["all_except"] or customer in rule["include_users"] or categories.intersection(rule["include_types"])):
                continue
            if kind == "greeting":
                if last_interaction and now_ms - last_interaction < rule["days"] * DAY_MS:
                    continue
            else:
                if rule["offline_only"] and is_online(owner):
                    continue
                schedule = rule["schedule"]
                if schedule == "custom" and not rule["from_ms"] <= now_ms < rule["until_ms"]:
                    continue
                if schedule == "outside_hours":
                    hours = self._hours.published(owner, now_ms / 1000)
                    if not hours["available"] or hours["open_now"]:
                        continue
                if any(item.get("business_reply") == "away" and item["sender_user_id"] == owner
                       and now_ms - item["created_at_ms"] < DAY_MS for item in history):
                    continue
            # Away takes priority when both rules match the same incoming message.
            template = templates[rule["template_id"]]
            messages = template["messages"]
            if any(any(message.get(kind) for kind in ("sticker", "gif", "photo", "file", "voice", "video_note"))
                   for message in messages):
                with self._state.account_settings_lock:
                    current = self.get(owner, kind)
                    current_template = self._state.account_features.get(owner, {}).get(
                        "quick_replies", {},
                    ).get(rule["template_id"], {})
                    if (not current["premium"] or not current["rule"]["enabled"]
                            or current["revision"] != config["revision"]
                            or current_template.get("revision") != template["revision"]):
                        return []
                    messages = self._template_messages(owner, rule["template_id"])
            return [{**message, "business_reply": kind} for message in messages]
        return []

    def _normalize(self, actor: str, kind: str, values: object, replies: dict) -> dict:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid automatic reply and recipients.")
        if not isinstance(values, dict):
            raise invalid
        enabled, all_except = values.get("enabled"), values.get("all_except")
        template_id = values.get("template_id", "")
        if (type(enabled) is not bool or type(all_except) is not bool
                or not isinstance(template_id, str) or len(template_id) > 64):
            raise invalid
        result = {"enabled": enabled, "template_id": template_id, "all_except": all_except}
        if enabled and not replies.get(template_id, {}).get("messages"):
            raise ServiceError(ErrorCode.QUICK_REPLY_NOT_FOUND, "Save at least one message in the reply template first.")
        for scope in ("include", "exclude"):
            types, users = values.get(f"{scope}_types", []), values.get(f"{scope}_users", [])
            if (not isinstance(types, list) or len(types) > len(RECIPIENT_CATEGORIES)
                    or any(item not in RECIPIENT_CATEGORIES for item in types)
                    or not isinstance(users, list) or len(users) > 100
                    or any(not isinstance(user, str) or user == actor or user not in self._state.users for user in users)):
                raise invalid
            result[f"{scope}_types"] = sorted(set(types))
            result[f"{scope}_users"] = sorted(set(users))
        if enabled and not all_except and not (result["include_types"] or result["include_users"]):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Select at least one recipient.")
        if kind == "greeting":
            days = values.get("days")
            if type(days) is not int or days not in INACTIVITY_DAYS:
                raise invalid
            result["days"] = days
        else:
            schedule, offline = values.get("schedule"), values.get("offline_only")
            start, end = values.get("from_ms", 0), values.get("until_ms", 0)
            if (schedule not in ("always", "outside_hours", "custom") or type(offline) is not bool
                    or type(start) is not int or type(end) is not int or not 0 <= start <= end <= MAX_TIMESTAMP_MS
                    or (schedule == "custom" and start == end)):
                raise invalid
            if enabled and schedule == "outside_hours" and not self._hours.published(actor, 0)["available"]:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Set your business hours first.")
            result.update(schedule=schedule, offline_only=offline, from_ms=start, until_ms=end)
        return result
