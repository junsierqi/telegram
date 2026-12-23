"""Validator for M147 — TYPING_PULSE wired through the desktop client.

Static analysis on the desktop client + transport sources confirming the
end-to-end typing loop is connected (server fanout was M146; this milestone
ships the UI half):

  1. transport/control_plane_client.h declares
     `AckResult send_typing_pulse(const std::string&, bool)`.
  2. transport/control_plane_client.cpp implements it via send_and_wait
     ("typing_pulse", payload) with a JSON body carrying conversation_id +
     is_typing.
  3. app_desktop/main.cpp:
     - includes <QTimer> + <QJsonDocument>;
     - has a functional single-shot expiry timer for independently expiring
       six-second per-user actions;
     - the composer_'s textEdited signal is wired to a debounced send
       that fires send_typing_pulse(true) at most once every 2s;
     - the push handler intercepts type=="typing_pulse" and calls
       handle_typing_pulse_push BEFORE the store_.apply_push path;
     - handle_typing_pulse_push parses the envelope, suppresses self-pulses,
       accepts known eligible peers independently of the selected chat,
       updates scoped ephemeral state and refreshes header/list presentation.

Pure static — runs without Qt.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path


REPO = Path(__file__).resolve().parent.parent
CP_H = REPO / "client" / "src" / "transport" / "control_plane_client.h"
CP_CPP = REPO / "client" / "src" / "transport" / "control_plane_client.cpp"
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"
STATE_H = MAIN.with_name("native_typing.h")
STATE_CPP = MAIN.with_name("native_typing.cpp")


def main() -> int:
    for p in (CP_H, CP_CPP, MAIN, STATE_H, STATE_CPP):
        if not p.exists():
            print(f"[FAIL] missing {p}")
            return 1
    h = CP_H.read_text(encoding="utf-8")
    cpp = CP_CPP.read_text(encoding="utf-8")
    m = MAIN.read_text(encoding="utf-8")

    print("[scenario] ControlPlaneClient declares + implements send_typing_pulse")
    assert re.search(r"AckResult\s+send_typing_pulse\s*\(", h), \
        "header must declare AckResult send_typing_pulse(...)"
    body = re.search(
        r"AckResult\s+ControlPlaneClient::send_typing_pulse\s*\([^)]*\)\s*\{(?P<b>.*?)\n\}",
        cpp, re.DOTALL,
    )
    assert body, "implementation body not found"
    impl = body.group("b")
    assert "send_and_wait" in impl, "implementation must call send_and_wait"
    assert '"typing_pulse"' in impl, "must dispatch typing_pulse type"
    assert "conversation_id" in impl and "is_typing" in impl, \
        "payload must contain conversation_id + is_typing"
    print("[ok ] transport client ships send_typing_pulse")

    print("[scenario] desktop main.cpp has the typing decay timer + debounce state")
    assert "QTimer* typing_decay_timer_" in m, "typing_decay_timer_ member missing"
    assert "qint64 last_typing_sent_ms_" in m, "last_typing_sent_ms_ member missing"
    state_h = STATE_H.read_text(encoding="utf-8")
    state = STATE_CPP.read_text(encoding="utf-8")
    assert "kNativeTypingLifetime = 6000" in state_h, "native per-user lifetime must be 6s"
    assert "typing_state_.nextExpiry()" in m and "next-desktop_ui::native_typing_now()" in m, \
        "functional timer must target the nearest individual expiry"
    assert "user.until = until" in state and "now >= user.until" in state, \
        "refresh and expiry must operate on each user's lifetime"
    assert "typing_decay_timer_->setSingleShot(true)" in m, \
        "decay timer must be single-shot"
    print("[ok ] timer + debounce state in place")

    print("[scenario] composer_->textEdited fires the debounced TYPING_PULSE(true)")
    block = re.search(
        r"QObject::connect\s*\(\s*composer_\s*,\s*&ComposerField::textEdited",
        m,
    )
    assert block, "composer textEdited handler missing"
    # The handler must check the 2s window AND call send_typing_pulse.
    # Find the next 600 chars after the connect to scan its lambda body.
    span = m[block.end():block.end() + 600]
    assert "2000" in span, "debounce window (2s) missing in textEdited handler"
    assert "send_typing_pulse(" in span, \
        "textEdited must dispatch send_typing_pulse"
    print("[ok ] composer drives debounced pulses")

    print("[scenario] push handler intercepts typing_pulse before store apply_push")
    push_start = m.find("next_client->set_push_handler(")
    assert push_start >= 0, "push handler installation missing"
    push_end = m.find("next_client->start_heartbeat(", push_start)
    assert push_end > push_start, "push handler boundary missing"
    push_block = m[push_start:push_end]
    assert "apply_frontend_push(type,envelope)" in push_block, \
        "real push handler must enter the shared frontend dispatch"
    normalized = m[m.index("void apply_frontend_push("):m.index("void handle_typing_pulse_push(")]
    typing_branch = re.search(
        r'if\s*\(\s*type\s*==\s*"typing_pulse"\s*\)\s*\{(?P<body>.*?)\n {8}\}',
        normalized, re.DOTALL,
    )
    assert typing_branch, "shared push route must contain the typing_pulse branch"
    typing_body = typing_branch.group("body")
    typing_dispatch = re.search(r"\n {12}handle_typing_pulse_push\(envelope\);", typing_body)
    store_dispatch = re.search(r"\bstore_\.apply_push\(\s*type\s*,\s*envelope\s*\)", normalized)
    assert typing_dispatch and store_dispatch and typing_branch.end() < store_dispatch.start(), \
        "shared push route must intercept typing_pulse before store_.apply_push"
    assert re.search(r"\n {12}return;\s*$", typing_body[typing_dispatch.end():]), \
        "typing updates must return before mutating the chat store"
    print("[ok ] push handler routes typing_pulse to handle_typing_pulse_push")

    print("[scenario] handle_typing_pulse_push parses + updates scoped peer actions")
    body_match = re.search(
        r"void\s+handle_typing_pulse_push\s*\([^)]*\)\s*\{(?P<b>.*?)\n\s{4}\}",
        m, re.DOTALL,
    )
    assert body_match, "handle_typing_pulse_push body not found"
    body = body_match.group("b")
    assert "QJsonDocument::fromJson" in body, "envelope must be parsed via QJsonDocument"
    assert "sender_user_id" in body and "is_typing" in body, \
        "must read sender_user_id + is_typing from the envelope"
    assert "current_user_id()" in body, \
        "must suppress self-pulses by comparing to current_user_id()"
    assert "conversation_view()" in body and "typing_peer_allowed(*found)" in body, \
        "must gate by known eligible peer without copying history"
    assert "selected_conversation_id()" not in body, "background peer actions must remain live"
    assert "sync_typing_scope()" in body and "typing_state_.applyPulse(current_typing_scope()" in body, \
        "incoming action must use the current actor/provider scope"
    assert "refresh_typing_ui()" in body, "must refresh list/header and nearest expiry"
    assert "store_.apply_push" not in body and "save_cache" not in body, \
        "ephemeral actions must not mutate or persist message history"
    assert "value.id == sender" in state, "Stop must remove only its sender"
    for field in ("client_.get()", "session_generation_", "store_.account_scope()", "store_.current_user_id()"):
        scope = m[m.index("desktop_ui::NativeTypingScope current_typing_scope()"):m.index("void sync_typing_scope()")]
        assert field in scope, f"typing scope must include {field}"
    print("[ok ] envelope parser, per-user lifetime, actor scope and ephemeral UI route wired")

    print("\nAll 5/5 scenarios passed.")
    return 0


if __name__ == "__main__":
    import traceback
    try:
        sys.exit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        traceback.print_exc()
        sys.exit(1)
    except Exception as exc:
        print(f"[FAIL] {type(exc).__name__}: {exc}")
        traceback.print_exc()
        sys.exit(1)
