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
    for token in (
        "QAbstractItemView::SingleSelection",
        'new QPushButton("Edit", dlg)',
        'new QPushButton("Share", dlg)',
        'new QPushButton("Delete", dlg)',
        "client->edit_contact",
        "client->share_contact",
        "client->remove_contact",
    ):
        require(token in text, f"missing Contacts action token: {token}")
    print("[ok ] Contacts dialog owns retained edit/share/delete actions and routes selected peers")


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
