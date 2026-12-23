from __future__ import annotations

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parent.parent
MAIN = ROOT / "client" / "src" / "app_desktop" / "main.cpp"
CLIENT_H = ROOT / "client" / "src" / "transport" / "control_plane_client.h"
CLIENT_CPP = ROOT / "client" / "src" / "transport" / "control_plane_client.cpp"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def scenario_profile_modal_box_shape() -> None:
    print("[scenario] Profile modal follows tdesktop info/profile box shape")
    text = MAIN.read_text(encoding="utf-8")
    for token in (
        'setObjectName("profileModal")',
        'resize(392, 401)',
        '"profileEditFirstName"',
        '"profileQrImage"',
        "show_edit_profile_dialog(name)",
    ):
        require(token in text, f"missing Profile modal token: {token}")
    print("[ok ] Profile modal uses compact box, top buttons and form-like fields")


def scenario_contacts_peer_list_actions() -> None:
    print("[scenario] Contacts dialog exposes peer_list_box-style actions")
    text = MAIN.read_text(encoding="utf-8")
    owners = {}
    for name in ("show_contacts_dialog", "show_peer_contact_form",
                 "run_detail_contact_action", "show_contact_card_recipient"):
        match = re.search(r"^    void " + re.escape(name) + r"\(.*?\)\s*\{(?P<body>.*?)^    \}",
                          text, re.DOTALL | re.MULTILINE)
        require(match is not None, f"missing Contacts action owner: {name}")
        owners[name] = match.group("body")
    contacts = owners["show_contacts_dialog"]
    for token in (
        "QAbstractItemView::SingleSelection",
        'new NativeBoxButton("Add Contact", dlg)',
        'new NativeBoxButton("Close", dlg)',
        'new NativeBoxButton("Delete", dlg)',
        'new NativeBoxButton("Cancel", dlg)',
        "add->setVisible(!selecting)",
        "refresh->setVisible(!selecting)",
        "remove->setVisible(selecting)",
        "cancel->setVisible(selecting)",
        "remove->setEnabled(!selection->busy() && count > 0)",
        "selection->blocks_navigation()",
        "QObject::connect(list, &QListWidget::itemClicked, dlg, open_contact)",
        "QObject::connect(list, &QListWidget::itemActivated, dlg, open_contact)",
        "context_valid()",
        "const auto selected = selection->selected_ids()",
        "backend.remove_contacts(ids)",
    ):
        require(token in contacts, f"missing Contacts action token: {token}")
    detail = owners["run_detail_contact_action"]
    for token in ('action==QLatin1String("edit_contact")',
                  "show_peer_contact_form(target_user_id,true)",
                  'action == QLatin1String("share_contact")',
                  "show_contact_card_recipient(str(target_user_id))",
                  "client->share_contact(target)", "client->remove_contact(target)"):
        require(token in detail, f"missing contact detail action route: {token}")
    require("client->edit_contact(target, display)" in owners["show_peer_contact_form"],
            "contact edit form must retain the real edit RPC")
    require("backend.send_contact_card(destination,contact)" in owners["show_contact_card_recipient"],
            "project contact sharing must submit to the selected recipient")
    print("[ok ] Contacts list keeps native selection actions and details retain edit/share/delete routes")


def scenario_right_panel_backend_actions() -> None:
    print("[scenario] right info panel routes Report/Leave/shared-media to backend")
    text = MAIN.read_text(encoding="utf-8")
    for token in (
        "client->leave_conversation(conversation, true)",
        "load_shared_media_page",
        "client->shared_media_page(conversation, request_kind, offset, 30)",
        '"shared_media_more"',
    ):
        require(token in text, f"missing right-panel backend token: {token}")
    require("void show_native_report_dialog(" in text and "void show_native_report_comment(" in text,
            "native report options/comment flow missing")
    report = text.split("void show_native_report_comment(", 1)[1].split("\n    void ", 1)[0]
    require(re.search(r"\b\w+\s*->\s*report_conversation\s*\(", report),
            "native report controller does not submit to the provider")
    require("generation==session_generation_" in report and "user==store_.current_user_id()" in report
            and "scope==store_.account_scope()" in report and "routeValid()" in report
            and "if(!guard || shutting_down_ || !send || !valid()) return;" in report,
            "report completion must guard the originating account/session")
    require("check_preview_reporting();" in text and "preview_report_attempts" in text,
            "actual native Report/provider request coverage missing")
    print("[ok ] right panel uses explicit backend contracts")


def scenario_transport_contracts() -> None:
    print("[scenario] transport client exposes tdesktop parity RPCs")
    header = CLIENT_H.read_text(encoding="utf-8")
    cpp = CLIENT_CPP.read_text(encoding="utf-8")
    for token in (
        "ContactShareResult",
        "SharedMediaPageResult",
        "edit_contact",
        "share_contact",
        "leave_conversation",
        "report_conversation",
        "shared_media_page",
    ):
        require(token in header, f"missing client declaration: {token}")
    for token in (
        '"contact_edit"',
        '"contact_share_request"',
        '"conversation_leave_request"',
        '"report_conversation_request"',
        '"shared_media_page_request"',
    ):
        require(token in cpp, f"missing client implementation token: {token}")
    print("[ok ] typed client wraps all new backend contracts")


def main() -> int:
    for scenario in (
        scenario_profile_modal_box_shape,
        scenario_contacts_peer_list_actions,
        scenario_right_panel_backend_actions,
        scenario_transport_contracts,
    ):
        scenario()
    print("\nAll 4/4 desktop tdesktop parity function scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
