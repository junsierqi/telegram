"""Controlled personal-channel acknowledgement faults on an owned real service."""
from __future__ import annotations

import json
from pathlib import Path
import threading
from typing import Any


def personal_channel_faults(
    app: Any, modes: tuple[str, ...], evidence: Path | None = None,
) -> list[dict[str, object]]:
    """Keep real persistence; change only outward correlation/readback metadata."""
    assert all(mode in ("before", "foreign", "stale", "after") for mode in modes)
    dispatch = app.dispatch
    events: list[dict[str, object]] = []
    pending: dict[str, tuple[str, int]] = {}
    lock = threading.RLock()
    clear_requests: dict[str, int] = {}

    def save_evidence() -> None:
        for event in events:
            event["clear_requests"] = clear_requests.get(str(event["actor"]), 0)
        if evidence is not None:
            evidence.write_text(json.dumps(events, sort_keys=True), encoding="utf-8")

    def observe(message: dict[str, Any], **kwargs: Any) -> dict[str, Any]:
        kind = message.get("type")
        if kind not in ("personal_channel_update_request", "personal_channel_get_request"):
            return dispatch(message, **kwargs)
        with lock:
            actor = message.get("actor_user_id", "")
            request = message.get("payload", {})
            if kind == "personal_channel_update_request" and request.get("conversation_id") == "":
                clear_requests[actor] = clear_requests.get(actor, 0) + 1
                save_evidence()
            if (kind == "personal_channel_update_request" and len(events) < len(modes)
                    and request.get("conversation_id") == ""):
                # The production getter authenticates this exact actor/session first.
                before = dispatch({**message, "type": "personal_channel_get_request",
                                   "payload": {}}, **kwargs)
                snapshot = before.get("payload", {})
                if (before.get("type") == "personal_channel_response"
                        and snapshot.get("channel") is not None
                        and snapshot.get("revision") == request.get("revision")):
                    mode = modes[len(events)]
                    response = before if mode == "before" else dispatch(message, **kwargs)
                    after = response.get("payload", {})
                    assert response.get("type") == "personal_channel_response"
                    assert mode == "before" or after.get("channel") is None
                    events.append({"mode": mode, "actor": actor,
                                   "before_revision": snapshot["revision"],
                                   "after_revision": after["revision"]})
                    save_evidence()
                    if mode in ("foreign", "stale"):
                        pending[actor] = (mode, snapshot["revision"])
                    return {**response, "correlation_id": "fixture_lost_personal_clear_ack"}
            response = dispatch(message, **kwargs)
            if (kind == "personal_channel_get_request" and actor in pending
                    and response.get("type") == "personal_channel_response"):
                mode, revision = pending.pop(actor)
                payload = dict(response["payload"])
                if mode == "foreign":
                    payload["user_id"] = "fixture_foreign_actor"
                else:
                    payload["revision"] = revision
                return {**response, "payload": payload}
            return response

    app.dispatch = observe
    return events
