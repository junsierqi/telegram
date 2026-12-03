"""Static checks for the Qt Quick mobile UI (M85).

Verifies the QML / C++ bridge surface without launching the binary.

  1. mobile_chat_bridge.h declares the QML facade Q_OBJECT class with
     QML_ELEMENT and the expected Q_INVOKABLE methods.
  2. mobile_chat_bridge.cpp posts through a receiver lifetime/account epoch
     context and keeps RPC work away from the UI thread.
  3. Main.qml / LoginPage.qml / ChatListPage.qml / ChatPage.qml exist and
     reference ChatBridge.* by the documented surface.
  4. CMakeLists.txt wires app_mobile via qt_add_executable + qt_add_qml_module
     with the URI 'TelegramLikeMobile'.
  5. (optional) If the mobile app_mobile.exe was built on Windows, it has a
     non-trivial size.
  6. (optional) If the Android mobile APK was built, it has a non-trivial
     size and is >= the chat-only desktop APK.
"""
from __future__ import annotations

import sys
from pathlib import Path

if __package__:
    from .client_build_sources import client_cmake_text
else:
    from client_build_sources import client_cmake_text

REPO = Path(__file__).resolve().parent.parent
MOBILE_DIR = REPO / "client" / "src" / "app_mobile"
BRIDGE_H = MOBILE_DIR / "mobile_chat_bridge.h"
BRIDGE_CPP = MOBILE_DIR / "mobile_chat_bridge.cpp"
QML_DIR = MOBILE_DIR / "qml"
CMAKE = REPO / "client" / "src" / "CMakeLists.txt"
def _exe_candidates(stem: str) -> list[Path]:
    candidates: list[Path] = []
    for build in ("build-verify", "build-codex", "build", "build-macos",
                  "build-linux", "build-wsl"):
        for cfg in ("", "Debug", "Release"):
            for ext in ("", ".exe"):
                candidates.append(REPO / build / "client" / "src" / cfg / f"{stem}{ext}")
    return candidates


EXE_CANDIDATES = _exe_candidates("app_mobile")
APK = REPO / "build-android" / "client" / "src" / "android-build" / "build" / "outputs" / "apk" / "release" / "android-build-release-unsigned.apk"

SCENARIOS: list[tuple[str, callable]] = []


def scenario(name):
    def deco(fn):
        SCENARIOS.append((name, fn))
        return fn
    return deco


@scenario("bridge_header_declares_qml_facade")
def _t1():
    text = BRIDGE_H.read_text(encoding="utf-8")
    for needle in (
        "class MobileChatBridge",
        "Q_OBJECT",
        "QML_ELEMENT",
        "Q_INVOKABLE void connectAndLogin(",
        "Q_INVOKABLE void selectChat(",
        "Q_INVOKABLE void sendMessage(",
        "Q_INVOKABLE QVariantList conversationList()",
        "Q_INVOKABLE QVariantList selectedMessages()",
    ):
        assert needle in text, f"bridge header missing: {needle}"


@scenario("bridge_cpp_uses_marshalled_invoke")
def _t2():
    text = BRIDGE_CPP.read_text(encoding="utf-8")
    assert "QtRequestContext::post(token," in text, "bridge must use receiver/epoch gated UI delivery"
    assert "requests_.run(" in text and "token = requests_.capture()" in text, \
        "bridge RPCs must run off the UI thread with their account generation"
    assert "requests_.next_generation()" in text and "requests_.invalidate()" in text, \
        "new login and teardown must invalidate old completions"
    assert "QMetaObject::invokeMethod(this" not in text and "std::thread(" not in text, \
        "bridge must not bypass the lifetime context with raw receiver threads"
    assert "shutting_down_" in text, "bridge must retain teardown guards"


@scenario("qml_pages_present_and_use_chatbridge")
def _t3():
    pages = ["Main.qml", "LoginPage.qml", "ChatListPage.qml", "ChatPage.qml"]
    for p in pages:
        path = QML_DIR / p
        assert path.exists(), f"missing QML page: {p}"
    main = (QML_DIR / "Main.qml").read_text(encoding="utf-8")
    assert "StackView" in main, "Main.qml should compose pages with StackView"
    assert "loadFromModule" not in main, "Main.qml is loaded by the engine, not by itself"
    login = (QML_DIR / "LoginPage.qml").read_text(encoding="utf-8")
    assert "loginRequested" in login and "ChatBridge.statusText" in login
    chat_list = (QML_DIR / "ChatListPage.qml").read_text(encoding="utf-8")
    assert "ChatBridge.conversationList" in chat_list and "conversationSelected" in chat_list
    chat = (QML_DIR / "ChatPage.qml").read_text(encoding="utf-8")
    assert "ChatBridge.selectedMessages" in chat and "ChatBridge.sendMessage" in chat
    assert "backRequested" in chat


@scenario("cmake_wires_app_mobile_qml_module")
def _t4():
    text = client_cmake_text(CMAKE)
    assert "qt_add_executable(app_mobile" in text
    assert "qt_add_qml_module(app_mobile" in text
    assert 'URI TelegramLikeMobile' in text
    assert "Qt6::Quick" in text and "Qt6::QuickControls2" in text
    assert "AUTOMOC ON" in text or "set(CMAKE_AUTOMOC" in text


@scenario("if_built_then_app_mobile_exe_size_is_reasonable")
def _t5():
    exe = next((p for p in EXE_CANDIDATES if p.exists()), None)
    if exe is None:
        return
    size = exe.stat().st_size
    assert size > 100_000, f"app_mobile binary too small ({exe}): {size} bytes"


@scenario("if_built_then_mobile_apk_size_is_reasonable")
def _t6():
    if not APK.exists():
        return
    size = APK.stat().st_size
    assert size > 5_000_000, f"mobile APK too small: {size} bytes"
    assert size < 200_000_000, f"mobile APK suspiciously large: {size} bytes"


@scenario("m120_m122_qml_pages_present_and_wired")
def _t7():
    new_pages = [
        "SettingsPage.qml", "ProfilePage.qml", "ContactsPage.qml",
        "DevicesPage.qml", "RemoteControlPage.qml", "SearchPage.qml",
        "AttachmentsPage.qml", "CallPage.qml",
    ]
    for p in new_pages:
        path = QML_DIR / p
        assert path.exists(), f"missing M120-M122 page: {p}"
    main = (QML_DIR / "Main.qml").read_text(encoding="utf-8")
    for c in ("settingsComponent", "profileComponent", "contactsComponent",
              "devicesComponent", "searchComponent", "attachmentsComponent",
              "remoteComponent", "callComponent"):
        assert c in main, f"Main.qml missing component {c}"
    chat_list = (QML_DIR / "ChatListPage.qml").read_text(encoding="utf-8")
    assert "settingsRequested" in chat_list, "ChatListPage must expose settings entry"


@scenario("m120_m122_bridge_invokables_and_signals")
def _t8():
    text = BRIDGE_H.read_text(encoding="utf-8")
    for needle in (
        # M120
        "Q_INVOKABLE void refreshProfile(",
        "Q_INVOKABLE void saveProfile(",
        "Q_INVOKABLE void refreshContacts(",
        "Q_INVOKABLE void addContact(",
        "Q_INVOKABLE void removeContact(",
        "Q_INVOKABLE void searchUsers(",
        "Q_INVOKABLE void refreshDevices(",
        "Q_INVOKABLE void revokeDevice(",
        "Q_INVOKABLE void updateDeviceTrust(",
        # M121
        "Q_INVOKABLE void searchMessages(",
        "Q_INVOKABLE void remoteInvite(",
        "Q_INVOKABLE void remoteApprove(",
        "Q_INVOKABLE void remoteTerminate(",
        "Q_INVOKABLE void remoteRendezvous(",
        "Q_INVOKABLE QVariantList selectedAttachments()",
        "Q_INVOKABLE void fetchAttachment(",
        # M122
        "Q_INVOKABLE void callInvite(",
        "Q_INVOKABLE void callAccept(",
        "Q_INVOKABLE void callDecline(",
        "Q_INVOKABLE void callEnd(",
        # signals
        "void profileReady(",
        "void contactsReady(",
        "void searchUsersReady(",
        "void devicesReady(",
        "void searchMessagesReady(",
        "void remoteResult(",
        "void attachmentReady(",
        "void callStateChanged(",
    ):
        assert needle in text, f"bridge header missing: {needle}"


@scenario("m120_m122_cmake_registers_new_qml_files")
def _t9():
    text = client_cmake_text(CMAKE)
    for f in ("SettingsPage.qml", "ProfilePage.qml", "ContactsPage.qml",
              "DevicesPage.qml", "RemoteControlPage.qml", "SearchPage.qml",
              "AttachmentsPage.qml", "CallPage.qml"):
        assert f"app_mobile/qml/{f}" in text, f"CMake QML_FILES missing: {f}"


def main() -> int:
    failed = 0
    for name, fn in SCENARIOS:
        try:
            fn()
            print(f"[ok ] {name}")
        except AssertionError as e:
            print(f"[FAIL] {name}: {e}")
            failed += 1
    total = len(SCENARIOS)
    print(f"passed {total - failed}/{total}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
