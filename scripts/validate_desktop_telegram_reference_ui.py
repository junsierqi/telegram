"""Static checks for the Telegram Desktop screenshot-parity shell.

The validator keeps the visual-parity slice honest without requiring a GUI:

- conversation list uses a custom delegate with avatar/title/snippet/time/unread roles
- sidebar exposes the hamburger button, rounded Search field, and birthday banner
- center chat surface hides developer-only advanced panels by default
- composer/header controls use Telegram-style icon buttons/placeholders
- light chat background uses the green Telegram-like wash from the references
- right details panel is a live profile/channel/group summary, not the settings form
- hamburger opens a Telegram-style account drawer
- Settings opens a centered modal matching the reference settings screen
- GUI smoke mode exists to exercise drawer/settings/profile interactions in app_desktop itself
"""
from __future__ import annotations

import re
import sys
from pathlib import Path


REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"
TOKENS = REPO / "client" / "src" / "app_desktop" / "design_tokens.h"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    main_cpp = MAIN.read_text(encoding="utf-8")
    tokens = TOKENS.read_text(encoding="utf-8")

    print("[scenario] custom Telegram-style conversation row delegate")
    require("class ChatListDelegate final" in main_cpp, "ChatListDelegate is missing")
    for role in ("ChatTitleRole", "ChatSnippetRole", "ChatTimeRole", "ChatUnreadRole", "ChatAvatarSeedRole",
                 "ChatPinnedRole", "ChatMutedRole", "ChatMentionRole", "ChatReactionRole", "ChatPollRole"):
        require(role in main_cpp, f"{role} must be defined and populated")
    require("setItemDelegate(new ChatListDelegate" in main_cpp, "chat list must use ChatListDelegate")
    require("drawEllipse(avatar)" in main_cpp, "delegate must paint circular avatars")
    delegate = main_cpp.split("class ChatListDelegate final", 1)[1].split("std::string guess_mime_type", 1)[0]
    for token in ('drawRoundedRect(rect,9.5,9.5)', 'QString::number(unread)', 'count.setPixelSize(12)',
                  'UnreadMutedActiveBackground', 'UnreadActiveForeground', 'native_icon("dialog_pin"',
                  'native_icon("dialog_mute"', 'ChatDeliveryRole', 'dialog_delivery_read'):
        require(token in delegate, f"native dialog state rendering missing: {token}")
    require('QRect quick(' not in delegate and 'QStringLiteral("P")' not in delegate,
            "non-native hover-plus and inferred poll badges must stay absent")
    print("[ok ] avatar/title/snippet/time/unread delegate is wired")

    print("[scenario] reference sidebar shell")
    require('setObjectName("hamburgerButton")' in main_cpp, "hamburger menu button missing")
    require('setObjectName("sidebarSearchInput")' in main_cpp, "rounded sidebar search input missing")
    require('setObjectName("sidebarFoldersTabs")' in main_cpp, "sidebar folders/filter tabs missing")
    require('"sidebarFolderTabActive"' in main_cpp, "active folder tab styling missing")
    require('setObjectName("birthdayBanner")' in main_cpp, "birthday banner missing")
    require('setPlaceholderText("Search")' in main_cpp, "search placeholder should match reference")
    print("[ok ] hamburger, search pill, and birthday banner are present")

    print("[scenario] center chat surface and composer polish")
    require('setPlaceholderText("Write a message...")' in main_cpp, "composer placeholder mismatch")
    require('message_search_results_->setVisible(false)' in main_cpp, "server search panel should be hidden by default")
    require('message_action_wrap->setVisible(false)' in main_cpp, "advanced message action strip should be hidden by default")
    require('transfer_wrap->setVisible(false)' in main_cpp, "transfer debug strip should be hidden by default")
    require('setObjectName("composerReplyBar")' in main_cpp and 'setObjectName("sendOptionsMenu")' in main_cpp,
            "composer must expose Telegram-style reply strip and send options")
    require('setObjectName("sendAsButton")' in main_cpp and 'setObjectName("sendAsMenu")' in main_cpp,
            "composer must expose send-as button and menu")
    require('voice_->setIcon(line_icon("voice"' in main_cpp,
            "composer must expose voice button state")
    require('setObjectName("attachmentDropOverlay")' in main_cpp,
            "composer must expose drag-to-send attachment overlay")
    require("qlineargradient(x1:0,y1:0,x2:1,y2:1" in main_cpp, "chat surface gradient missing")
    require('"#dbddbb"' in tokens, "Classic fallback should use the first native gradient color")
    print("[ok ] chat area and composer match the screenshot direction")

    print("[scenario] right-side details panel is available like the reference")
    require("details_panel_->setVisible(true)" in main_cpp, "right details panel should be visible by default")
    require('details_toggle_btn_->setToolTip(QStringLiteral("Show or hide info panel"))' in main_cpp,
            "header must expose a dedicated right info panel toggle")
    require("QObject::connect(details_toggle_btn_, &QToolButton::clicked" in main_cpp,
            "right info panel toggle must be clickable")
    require("QToolButton#hamburgerButton, QToolButton#chatInfoBtn" in main_cpp, "icon toolbutton styling missing")
    require("QStatusBar" in main_cpp and "max-height:0px" in main_cpp, "status bar should not consume visible screenshot space")
    print("[ok ] details panel and chrome styling are wired")

    print("[scenario] 1:1 right profile/channel/group summary panel")
    require("details_stack_" in main_cpp, "details panel must use a stack so info and legacy settings are separated")
    for token in ("profileDetailsPage", "detailAvatar", "detailTitle", "detailSubtitle",
                  "detailLink", "detailMediaRows", "detailMembers"):
        require(token in main_cpp, f"{token} missing from details profile page")
    require("void update_details_profile_panel()" in main_cpp, "details profile page must be refreshed from selected chat")
    require("update_details_profile_panel();" in main_cpp, "render_store must refresh the details profile panel")
    require("setToolButtonStyle(Qt::ToolButtonTextUnderIcon)" in main_cpp,
            "right panel action buttons should use Telegram-like icon-over-text layout")
    require("set_detail_media_rows" in main_cpp and "QListWidgetItem(line_icon(icon_key" in main_cpp,
            "right panel media rows must use drawn line icons instead of rich-text glyph rows")
    for token in ("set_detail_action_texts", "add_detail_notification_row", "Share this contact",
                  "MEMBERS", "Leave channel", "Report"):
        require(token in main_cpp, f"typed right info panel content missing: {token}")
    require("CONTACT ACTIONS" not in main_cpp,
            "one-to-one user info should keep contact actions as direct rows, not a legacy section title")
    print("[ok ] right panel has live chat/contact/channel summary content")

    print("[scenario] screenshot #4 hamburger account drawer")
    require("void show_account_drawer()" in main_cpp, "account drawer function missing")
    require('setObjectName("accountDrawer")' in main_cpp, "account drawer object name missing")
    for token in ("kMainMenuWidth = 274", "kMainMenuCoverHeight = 134",
                  "kDialogsRowHeight = 62", "kDialogsPhotoSize = 46"):
        require(token in main_cpp, f"tdesktop source layout token missing: {token}")
    for label in ("My Profile", "Wallet", "New Group", "New Channel", "Contacts",
                  "Calls", "Saved Messages", "Settings", "Night Mode"):
        require(label in main_cpp, f"drawer row missing: {label}")
    require("class NativeDrawerRow" in main_cpp and "setFixedHeight(40)" in main_cpp,
            "native drawer rows must use the original40px height")
    require("QIcon line_icon" in main_cpp, "single-color drawn line icon helper missing")
    require('add_row("profile", "My Profile")' in main_cpp,
            "drawer rows must use drawn line icons instead of emoji text prefixes")
    require("AccountDrawerLayer" in main_cpp and "accountDrawerLayer" in main_cpp,
            "drawer must be an in-window layer, matching tdesktop MainMenu behavior")
    require("drawerSlideAnimation" in main_cpp and "syncDrawerGeometry" in main_cpp
            and "(progress_ - 1.0) * drawer->width()" in main_cpp,
            "drawer position and geometry refresh must share continuous animation progress")
    require("[this] { show_account_drawer(); }" in main_cpp, "hamburger must open the account drawer")
    require("closeRequested" in main_cpp and "mousePressEvent(QMouseEvent* event) override" in main_cpp,
            "drawer layer must close from outside clicks")
    require('setObjectName("drawerAccountSwitcher")' in main_cpp
            and 'setObjectName("drawerNightAnimatedToggle")' in main_cpp,
            "drawer must expose account switcher and animated night toggle")
    print("[ok ] hamburger opens a Telegram-like left account drawer")

    print("[scenario] screenshot #5 centered settings modal")
    require("void show_settings_dialog()" in main_cpp, "settings modal function missing")
    require('setObjectName("settingsModal")' in main_cpp, "settings modal object name missing")
    for label in ("Language", "Connection type", "Default (TCP used)", "Show tray icon",
                  "Use monochrome icon", "Show taskbar icon", "Use system window frame",
                  "Default interface scale", "Classic", "Day", "Tinted", "Night",
                  "Telegram FAQ"):
        require(label in main_cpp, f"settings modal row missing: {label}")
    require("settingsCheckBox" in main_cpp and "settingsToggleOn" in main_cpp,
            "settings modal must use Telegram-style checkbox/toggle surfaces")
    require("QSlider(Qt::Horizontal)" in main_cpp, "settings modal must include interface scale slider")
    require("show_settings_dialog();" in main_cpp, "settings drawer row must open centered settings dialog")
    print("[ok ] settings opens as a Telegram-style centered modal")

    print("[scenario] contacts flow uses Telegram-style modal backed by real RPCs")
    require("void show_contacts_dialog()" in main_cpp, "contacts modal function missing")
    require('setObjectName("contactsModal")' in main_cpp, "contacts modal object name missing")
    require('setObjectName("contactsSearchInput")' in main_cpp, "contacts modal search/add input missing")
    require("client->list_contacts()" in main_cpp and "client->add_contact(user_id)" in main_cpp,
            "contacts modal must use real contact RPCs")
    contacts = re.search(r"^    void show_contacts_dialog\(\)\s*\{(?P<body>.*?)^    \}",
                         main_cpp, re.DOTALL | re.MULTILINE)
    require(contacts is not None, "contacts modal owner body missing")
    contacts_body = contacts.group("body")
    require('target.rfind("u_", 0) != 0' in contacts_body
            and "client->search_users(target, explicitHandle ? 50 : 1)" in contacts_body
            and re.search(r"qstr\(user\.username\)\.compare\(qstr\(target\)\.mid\(1\), "
                          r"Qt::CaseInsensitive\)\s*==\s*0\b", contacts_body),
            "contacts modal should resolve usernames/display names before add_contact")
    require("std::find_if(found.results.begin(), found.results.end()" in contacts_body
            and "!found.ok || match == found.results.end()" in contacts_body
            and re.search(r"if \(result\.error_code\.empty\(\)\)\s*\{\s*"
                          r"result = client->add_contact_with_alias\(user_id, alias\);", contacts_body),
            "contacts modal must reject failed lookup before submitting the resolved contact and alias")
    require("--smoke-two-client-flow" in main_cpp, "desktop binary must expose two-client real-backend smoke")
    two_client = REPO / "scripts" / "validate_desktop_two_client_flow.py"
    require(two_client.exists(), "two-client backend flow validator missing")
    require("--smoke-two-client-flow" in two_client.read_text(encoding="utf-8"),
            "two-client validator must run the desktop binary flow")
    print("[ok ] contacts modal and real two-client flow validator are wired")

    print("[scenario] startup uses real login/network state instead of mock chat data")
    require('std::string conversation;' in main_cpp,
            "desktop GUI must not default into conv_alice_bob on startup")
    require('std::string user;' in main_cpp and 'std::string password;' in main_cpp,
            "desktop GUI login form must not ship with Alice/Bob test credentials prefilled")
    gui_smoke_start = main_cpp.find("static transport::SyncResult gui_smoke_reference_sync()")
    gui_smoke_end = main_cpp.find("bool capture_gui_smoke_reference_shell_states()", gui_smoke_start)
    runtime_main_cpp = main_cpp
    if gui_smoke_start >= 0 and gui_smoke_end > gui_smoke_start:
        runtime_main_cpp = main_cpp[:gui_smoke_start] + main_cpp[gui_smoke_end:]
    hello_pos = runtime_main_cpp.find("Hello Blake")
    if hello_pos >= 0:
        nearby = runtime_main_cpp[max(0, hello_pos - 260):hello_pos + 260]
        require("args_.gui_smoke" in nearby,
                "screenshot-only contact aliases must not appear in runtime UI")
    for fake_text in ('t.me/example', 'XZMQ   online   owner', 'last seen 3/31/2025',
                      '40 similar channels', '4 files', '4 voice messages',
                      '1 group in common'):
        require(fake_text not in main_cpp, f"runtime UI must not contain screenshot/mock data: {fake_text}")
    require('remembered.setValue(QStringLiteral("auth/remembered"), true)' in main_cpp,
            "successful login must persist a remembered login marker")
    require("has_remembered_login_" in main_cpp and "connecting_" in main_cpp,
            "startup must model remembered-login reconnect/loading state")
    require('setObjectName("connectionNotice")' in main_cpp and "last_connection_error_" in main_cpp,
            "remembered-login connection failure must show an in-window no-network notice")
    require('setObjectName("reconnectIndicator")' in main_cpp and "Waiting for network" in main_cpp,
            "remembered-login no-network state should mirror reference-25 with a sidebar loading indicator")
    require("void show_login_dialog()" in main_cpp and 'setObjectName("loginModal")' in main_cpp,
            "first-run startup must show a Telegram-style login prompt")
    constructor = main_cpp.split("explicit DesktopWindow(", 1)[1].split("~DesktopWindow() override", 1)[0]
    startup = re.search(r"^    void start_saved_account_or_login\(\)\s*\{(?P<body>.*?)^    \}",
                        main_cpp, re.DOTALL | re.MULTILINE)
    require(startup is not None, "saved-account startup owner body missing")
    startup_body = startup.group("body")
    require("if (!account_owner_ && !domain_owner_)" in constructor
            and re.search(r"else if \(!args_\.gui_smoke\)\s*\{\s*"
                          r"QTimer::singleShot\(180, this, \[this\] \{ start_saved_account_or_login\(\); \}\);",
                          constructor)
            and "if (local_desktop_locked_ || logged_in_ || connecting_)" in startup_body
            and "if (load_saved_accounts() && !saved_accounts_.active.isEmpty())" in startup_body
            and "restore_saved_account(saved_accounts_.active);" in startup_body
            and "if (runtime->session()->valid())" in startup_body
            and "restore_saved_account(qstr(runtime->session()->key()));" in startup_body
            and re.search(r"show_login_dialog\(\);\s*\}\s*else\s*\{\s*show_login_dialog\(\);",
                          startup_body),
            "first-run login prompt should open automatically")
    require('conversations_->setStatus(QStringLiteral("Log in to Telegram-like"))' in main_cpp and "Log in to start messaging" in main_cpp,
            "logged-out startup must visibly explain how to log in")
    require("login_dialog_->accept();" in main_cpp and "login_status_->setText(qstr(\"Connection failed: \" + message))" in main_cpp,
            "login modal must wait for real server auth result instead of closing immediately")
    login_dialog_body = main_cpp[main_cpp.find("void show_login_dialog()"):main_cpp.find("void show_contacts_dialog()")]
    require("dlg->accept();" not in login_dialog_body,
            "login button must not close the modal before server login/register succeeds")
    bubble_cpp = (REPO / "client" / "src" / "app_desktop" / "bubble_list_view.cpp").read_text(encoding="utf-8")
    bubble_h = (REPO / "client" / "src" / "app_desktop" / "bubble_list_view.h").read_text(encoding="utf-8")
    require("setEmptyStateText" in bubble_cpp and "Select a chat to start messaging" in bubble_h,
            "center pane must show Telegram-style empty-chat prompt")
    print("[ok ] startup no longer opens a fake/default contact conversation")

    print("[scenario] New Group/New Channel/Search/Attachment use Telegram-style entry points")
    for token in ('setObjectName("newGroupModal")', 'setObjectName("newChannelModal")',
                  'setObjectName("searchResultsModal")', 'setObjectName("searchResultsList")',
                  'setObjectName("telegramCreateInput")'):
        require(token in main_cpp, f"Telegram-style interaction modal missing: {token}")
    require("void show_conversation_create_dialog(bool channel_mode)" in main_cpp,
            "New Group/New Channel must open a Telegram-style create dialog")
    require("client->create_group(ids,title,timer)" in main_cpp
            and "api.create_channel(title,description,username)" in main_cpp,
            "create dialogs must use the group and channel service methods")
    require("show_search_results_dialog(chat_filter_->text().trimmed())" in main_cpp,
            "sidebar search should open the Telegram-style search results surface")
    require("menu.addAction(line_icon(\"photo\"" in main_cpp and "Save Received File" in main_cpp,
            "attachment button must open a Telegram-style attachment menu")
    print("[ok ] primary interaction entry points moved out of debug controls")

    print("[scenario] chat wallpaper and executable GUI smoke")
    require("paintTelegramDoodleWallpaper" in (REPO / "client" / "src" / "app_desktop" / "bubble_list_view.cpp").read_text(encoding="utf-8"),
            "BubbleListView must paint Telegram doodle wallpaper")
    require("--gui-smoke" in main_cpp, "app_desktop must expose --gui-smoke")
    require("run_gui_interaction_smoke" in main_cpp, "GUI interaction smoke method missing")
    require("smoke_click_hamburger();" in main_cpp,
            "GUI smoke must invoke the hamburger pointer driver")
    pointer_start = main_cpp.index("void smoke_click_hamburger()")
    pointer_end = main_cpp.index("bool verify_native_frontend_components()", pointer_start)
    pointer_driver = main_cpp[pointer_start:pointer_end]
    require(all(token in pointer_driver for token in (
        "QEvent::MouseButtonPress", "QEvent::MouseButtonRelease",
        "QApplication::sendEvent(hamburger_button_,&press)",
        "QApplication::sendEvent(hamburger_button_,&release)")),
        "hamburger regression must send both real Qt mouse-handler events")
    require("details_toggle_btn_->click()" in main_cpp, "GUI smoke must exercise right info panel toggle")
    require("drawerSettingsButton" in main_cpp and "settings->click()" in main_cpp,
            "GUI smoke must actually click drawer Settings")
    for shot in (
        "main-window",
        "account-drawer",
        "side-menu-overlay",
        "side-menu-empty-scrolled",
        "service-chat",
        "channel-pinned-unread",
        "profile-modal",
        "new-group-dialog",
        "new-channel-dialog",
        "contacts-dialog",
        "logined-no-network",
        "settings-modal",
    ):
        require(shot in main_cpp, f"GUI smoke must save {shot} screenshot")
    for token in ("desktop gui smoke ok", "account drawer did not open", "settings modal did not open"):
        require(token in main_cpp, f"GUI smoke marker missing: {token}")
    diff_script = (REPO / "scripts" / "validate_desktop_image_diff.py").read_text(encoding="utf-8")
    require("def read_png" in diff_script and "def diff_images" in diff_script,
            "pixel diff validator must decode and compare PNGs")
    gui_smoke = (REPO / "scripts" / "validate_desktop_gui_smoke.py").read_text(encoding="utf-8")
    require("validate_desktop_image_diff.py" in gui_smoke,
            "GUI smoke validator must run pixel diff after screenshots")
    print("[ok ] doodle wallpaper and executable GUI smoke are wired")

    print("\nAll 11/11 desktop reference UI scenarios passed.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        raise SystemExit(1)
