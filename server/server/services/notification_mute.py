"""Atomic notification-rule and legacy peer-mute settlement.

Callers own conversation preferences, account settings and persistence, in that
order. Delivery policy readers hold account settings through this transaction.
"""

from __future__ import annotations

from copy import deepcopy

from ..protocol import ErrorCode, ServiceError
from ..state import ConversationMuteEntry, ConversationRecord, InMemoryState
from .conversation_preferences import (
    advance_preference_version,
    restore_preference_version,
)


def conversation_category(conversation: ConversationRecord) -> str:
    return {"group": "groups", "channel": "channels"}.get(
        conversation.effective_peer_kind, "private")


def project_peer_mutes(state: InMemoryState, user_id: str, rules: dict, now_ms: int) -> dict:
    """Expose active legacy scalar mutes without changing their stored values."""
    result = deepcopy(rules)
    for (owner, peer), mute in state.conversation_mutes.copy().items():
        if owner != user_id or not (mute.muted_until_ms < 0 or mute.muted_until_ms > now_ms):
            continue
        conversation = state.conversations.get(peer)
        if (conversation is None or user_id not in conversation.participant_user_ids
                or (conversation.effective_peer_kind == "user"
                    and len(conversation.participant_user_ids) == 1)):
            continue
        entry = result["exceptions"].setdefault(peer, {
            "category": conversation_category(conversation), "muted_until_ms": None,
            "sound_enabled": True, "inherit_sound": True, "preview_enabled": None,
        })
        entry["muted_until_ms"] = -1 if mute.muted_until_ms < 0 else mute.muted_until_ms
    return result


def save_notification_mutes(
        state: InMemoryState, user_id: str, previous_account: dict | None,
        before_rules: dict, rules: dict, mute_updates: dict[str, int | None],
        *, preserve_legacy_negative: bool = True) -> None:
    """Commit only logical rule/scalar changes; restore all versions on failure."""
    changed_rules = rules != before_rules
    changed_mutes = {}
    for peer, until in mute_updates.items():
        previous = state.conversation_mutes.get((user_id, peer))
        old_until = previous.muted_until_ms if previous is not None else 0
        desired = until or 0
        if old_until == desired or (preserve_legacy_negative and old_until < 0 and desired < 0):
            continue
        changed_mutes[peer] = (previous, desired,
                               state.conversation_preference_versions.get((user_id, peer)))
    if not changed_rules and not changed_mutes:
        return
    if changed_rules and rules["revision"] >= 2_147_483_647:
        raise ServiceError(ErrorCode.UNKNOWN, "Notification settings version is unavailable.")
    try:
        if changed_rules:
            stored_rules = deepcopy(rules)
            stored_rules["revision"] += 1
            state.account_settings[user_id] = {
                **(previous_account or {}), "notification_rules": stored_rules,
            }
        for peer, (_, desired, _) in changed_mutes.items():
            key = (user_id, peer)
            if desired:
                state.conversation_mutes[key] = ConversationMuteEntry(
                    user_id=user_id, conversation_id=peer, muted_until_ms=desired,
                )
            else:
                state.conversation_mutes.pop(key, None)
            advance_preference_version(state, user_id, peer)
        state.save_runtime_state()
    except Exception:  # noqa: BLE001 - Restore every staged domain on any save failure.
        if previous_account is None:
            state.account_settings.pop(user_id, None)
        else:
            state.account_settings[user_id] = previous_account
        for peer, (previous, _, previous_version) in changed_mutes.items():
            key = (user_id, peer)
            if previous is None:
                state.conversation_mutes.pop(key, None)
            else:
                state.conversation_mutes[key] = previous
            restore_preference_version(state, user_id, peer, previous_version)
        raise ServiceError(ErrorCode.UNKNOWN, "Notification settings could not be saved.") from None
