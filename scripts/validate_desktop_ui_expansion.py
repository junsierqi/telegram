"""Static checks for the desktop UI parity expansion slice.

Covers the implementation list requested after RC-001/003/004/005/006:
login/onboarding states, richer message surfaces, right-info tabs, and
productized settings entry points for Advanced capabilities.
"""
from __future__ import annotations

import re
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"
BUBBLE_H = REPO / "client" / "src" / "app_desktop" / "bubble_list_view.h"
BUBBLE_CPP = REPO / "client" / "src" / "app_desktop" / "bubble_list_view.cpp"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    main_cpp = MAIN.read_text(encoding="utf-8")
    bubble_h = BUBBLE_H.read_text(encoding="utf-8")
    bubble_cpp = BUBBLE_CPP.read_text(encoding="utf-8")

    print("[scenario] login onboarding exposes password, phone and QR states")
    for token in (
        'setObjectName("loginModeTabs")',
        'setObjectName("loginWelcomePage")',
        'setObjectName("loginPhonePage")',
        'setObjectName("loginQrPage")',
        'setObjectName("loginQrPlaceholder")',
        'setObjectName("loginPhoneInput")',
        'setObjectName("loginPhoneCodeInput")',
        'setObjectName("loginHeroBanner")',
        'setObjectName("loginSettingsButton")',
        'setObjectName("loginAdvancedFields")',
    ):
        require(token in main_cpp, f"missing login state token: {token}")
    print("[ok ] login modal has explicit onboarding modes")

    print("[scenario] right info panel has tabbed media/files/links/voice and member search")
    for token in (
        'detail_media_tabs_ = new QTabWidget()',
        'setObjectName("detailMediaTabs")',
        'setObjectName("detailFilesRows")',
        'setObjectName("detailLinksRows")',
        'setObjectName("detailVoiceRows")',
        'setObjectName("detailMemberSearch")',
    ):
        require(token in main_cpp, f"missing detail panel token: {token}")
    print("[ok ] right info panel has tabbed content sections")

    print("[scenario] Advanced capabilities have productized settings entry points")
    for token in (
        '"Privacy"',
        '"Chat Tools"',
        'setObjectName("accountExportShortcut")',
        'setObjectName("accountTwoFaShortcut")',
        'setObjectName("privacyBlockButton")',
        'setObjectName("privacyMuteButton")',
        'setObjectName("chatToolsSaveDraft")',
        'setObjectName("chatToolsCreatePoll")',
        'advanced_export_action();',
        'advanced_block_action(true);',
        'advanced_poll_create_action();',
    ):
        require(token in main_cpp, f"missing productized advanced token: {token}")
    print("[ok ] account/privacy/chat settings expose Advanced flows")

    print("[scenario] bubble renderer has rich message surfaces")
    for token in ("FilenameRole", "SizeBytesRole", "fileCardHeight", "pollCardHeight", "systemHeight"):
        require(token in bubble_h or token in bubble_cpp, f"missing bubble role/layout token: {token}")
    for token in (
        'text.startsWith(QStringLiteral("[date]"))',
        'sample_system_message(index)',
        'sample_poll_message(index)',
        'BottomViewsRole',
        'BottomRepliesRole',
        'BottomForwardsRole',
        'parsed_meta_count',
        'strip_message_markers',
        'message_bottom_info(index, formatTime(createdMs), edited)',
        'imageInfoBounds',
        'native_image_info_color',
        'footerInk',
        'native_reaction_chips',
        'native_emoji_pixmap(chip.symbol,18',
        'reactionRects',
        'emit messageReactionRequested(id,token)',
        'drawEllipse(circle)',
        'VoicePlayingRole',
        'attachmentCardRect',
        'drawRoundedRect(poll',
        'QStringLiteral("Attachment")',
    ):
        require(token in bubble_cpp, f"missing rich bubble rendering token: {token}")
    footer = bubble_cpp.partition("QString message_bottom_info(")[2].partition("\n}")[0]
    for token in (
        "bottom_info_text(time_text, QString(), edited,",
        "index.data(BubbleMessageModel::ScheduleRepeatPeriodRole).toInt()",
        "index.data(BubbleMessageModel::BusinessBotAuthorRole).toMap()",
    ):
        require(token in footer, f"missing shared message footer token: {token}")
    # These are opt-in sample surfaces. Literal provider message content must
    # not acquire a service/poll role merely by matching a demonstration tag.
    # Actual Qt behavior is covered by the Main literal-marker fixture.
    for kind in ("system", "poll"):
        match = re.search(
            rf"bool\s+sample_{kind}_message\(const QModelIndex& index\)\s*\{{([^}}]+)\}}",
            bubble_cpp,
        )
        require(match is not None, f"missing explicit sample {kind} predicate")
        body = match.group(1)
        require("SampleMetadataRole" in body and "&&" in body and f'"[{kind}]"' in body,
                f"{kind} content classification must require sample metadata")
        predicate = "native_service_message" if kind == "system" else "sample_poll_message"
        require(len(re.findall(
            rf"const bool {kind}Message\s*=\s*{predicate}\(index\)",
            bubble_cpp,
        )) == 2, f"{kind} measurement and painting must share the sample predicate")
    service = re.search(
        r"bool\s+native_service_message\(const QModelIndex& index\)\s*\{([^}]+)\}",
        bubble_cpp,
    )
    require(service is not None
            and "index.data(BubbleMessageModel::PinServiceRole).toBool()" in service.group(1)
            and "|| sample_system_message(index)" in service.group(1),
            "native service messages must use the typed pin role or metadata-gated sample")
    require(re.search(r"if\s*\(\s*sample_metadata\s*&&\s*text\.startsWith",
                      bubble_cpp) is not None,
            "demonstration marker stripping must require sample metadata")
    require("messages_->setSampleMetadataEnabled(sample_message_markers_enabled())" in main_cpp
            and "sample_message_markers_enabled()&&text.rfind(prefix,0)==0" in main_cpp,
            "Main and renderer must share the explicit sample policy")
    policy = re.search(r"bool\s+sample_message_markers_enabled\(\)\s*const\s*\{([^}]+)\}",
                       main_cpp)
    require(policy is not None and "args_.gui_smoke" in policy.group(1)
            and "args_.ui_preview" in policy.group(1) and "||" in policy.group(1),
            "sample policy must be restricted to explicit fixture modes")
    require("check_preview_literal_marker_policy" in main_cpp,
            "actual ordinary-message/context/notification regression missing")
    require("check_preview_photo_information" in main_cpp, "actual captioned/bare photo render regression missing")
    print("[ok ] bubble delegate renders sample-only service/poll, file and shared photo surfaces")

    print("[scenario] tdesktop-like composer action affordances")
    for token in (
        'setObjectName("composerReplyBar")',
        'show_composer_reply_bar(message_id',
        'setObjectName("sendOptionsMenu")',
        'setObjectName("sendAsMenu")',
        'setObjectName("sendAsButton")',
        'voice_->setIcon(line_icon("voice"',
        'setObjectName("attachmentDropOverlay")',
        '"attachmentDropPhotoZone"',
        '"attachmentDropFileZone"',
        'dragEnterEvent(QDragEnterEvent* event) override',
        'class NativeSendFilesDialog final',
        'prepare_desktop_file(path)',
        'page->contextValid=valid',
        'upload_prepared_attachments(files,live ? caption_state.text : caption,peer,restore_failed,options,caption_state)',
        'send_attachments(paths,asPhotos)',
        'attachment_drop_allowed()',
        'zone->containsDrop(zone->mapFrom(this,event->position().toPoint()))',
        'send_voice_attachment()',
        'get_int(',
    ):
        require(token in main_cpp, f"missing composer/drop token: {token}")
    require(
        "client->send_message(conversation,text,silent,scheduled_at_ms)"
        in re.sub(r"\s+", "", main_cpp),
        "missing legacy composer send invocation",
    )
    require('Queued %1 dropped file%2' not in main_cpp,
            'dragging must prepare confirmation, not claim a queued upload')
    print("[ok ] composer reply strip, send menu and drag overlay are wired")

    print("\nAll 5/5 desktop UI expansion scenarios passed.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        raise SystemExit(1)
