# Included from client/src: retain its source/binary context for stable paths.
# Desktop-only Widgets, resources, native adapters and host packaging.
# qt_add_executable is the modern Qt 6 API that knows how to package the
# binary differently per platform (plain .exe on Windows, .so wrapped in
# an APK on Android). Falls back to add_executable on older Qt builds.
if(COMMAND qt_add_executable)
    qt_add_executable(app_desktop
        app_desktop/main.cpp
            # M138: BubbleListView replaces the QTextBrowser-based message
        # area so layout (float/max-width/border-radius/gradient) works
        # via QPainter instead of Qt's limited rich-text engine.
        app_desktop/bubble_list_view.cpp
        app_desktop/bubble_list_view.h
        # M140: animated typing indicator (3-dot pulse) for the chat header.
        app_desktop/typing_indicator.cpp
        app_desktop/typing_indicator.h
    )
else()
    add_executable(app_desktop
        app_desktop/main.cpp
        app_desktop/bubble_list_view.cpp
        app_desktop/bubble_list_view.h
        app_desktop/typing_indicator.cpp
        app_desktop/typing_indicator.h
    )
endif()
add_library(chat_desktop_language_resources STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/localization/language_resources.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/localization/language_resources.h")
target_include_directories(chat_desktop_language_resources PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_language_resources PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_language_resources PUBLIC client_core Qt6::Core)
target_link_libraries(app_desktop PRIVATE chat_desktop_language_resources)

add_library(chat_desktop_intro_language STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/localization/intro_language_suggestion_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/localization/intro_language_suggestion_controller.h")
target_include_directories(chat_desktop_intro_language PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_intro_language PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_intro_language PUBLIC chat_desktop_language_resources Qt6::Widgets)
target_link_libraries(app_desktop PRIVATE chat_desktop_intro_language)
if(MSVC)
    target_compile_options(chat_desktop_intro_language PRIVATE /utf-8 /bigobj)
endif()
target_sources(app_desktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/language_packs_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/language_packs_smoke.h")
target_sources(app_desktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/windows_native_diagnostics.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/windows_native_diagnostics.h")
target_sources(app_desktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/caption_palette_probe.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/caption_palette_probe.h")
target_sources(app_desktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/label_palette_probe.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/label_palette_probe.h")
target_sources(app_desktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/phone_sign_in_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/phone_sign_in_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/accounts/signup_photo_button.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/accounts/signup_photo_button.h")
if(WIN32)
    target_compile_definitions(app_desktop PRIVATE NOMINMAX)
endif()
add_executable(language_resources_test
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/language_resources_test.cpp")
target_link_libraries(language_resources_test PRIVATE chat_desktop_language_resources)
if(MSVC)
    target_compile_options(chat_desktop_language_resources PRIVATE /utf-8 /bigobj)
    target_compile_options(language_resources_test PRIVATE /utf-8 /bigobj)
endif()

add_library(chat_desktop_pin_actions STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/history/pin_service_text.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/history/pin_service_text.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/history/pinned_messages_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/history/pinned_messages_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/notifications/actor_policy_cache.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/notifications/actor_policy_cache.h"
)
set_target_properties(chat_desktop_pin_actions PROPERTIES AUTOMOC ON)
target_include_directories(chat_desktop_pin_actions PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_pin_actions PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_pin_actions PUBLIC client_core Qt6::Core)
target_link_libraries(app_desktop PRIVATE chat_desktop_pin_actions)
add_library(chat_desktop_mentions STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/history/message_mentions_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/history/message_mentions_controller.h")
target_include_directories(chat_desktop_mentions PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_mentions PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_mentions PUBLIC client_core Qt6::Core)
target_link_libraries(app_desktop PRIVATE chat_desktop_mentions)
add_executable(pin_notification_policy_test
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/pin_notification_policy_test.cpp")
target_link_libraries(pin_notification_policy_test PRIVATE chat_desktop_pin_actions)
add_executable(pinned_messages_controller_test
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/pinned_messages_controller_test.cpp")
target_link_libraries(pinned_messages_controller_test PRIVATE chat_desktop_pin_actions)
add_executable(message_mentions_controller_test
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/message_mentions_controller_test.cpp")
target_link_libraries(message_mentions_controller_test PRIVATE chat_desktop_mentions)
if(MSVC)
    target_compile_options(chat_desktop_pin_actions PRIVATE /utf-8 /bigobj)
    target_compile_options(chat_desktop_mentions PRIVATE /utf-8 /bigobj)
    target_compile_options(pin_notification_policy_test PRIVATE /utf-8 /bigobj)
    target_compile_options(pinned_messages_controller_test PRIVATE /utf-8 /bigobj)
endif()

target_sources(app_desktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/group_pin_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/group_pin_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/private_pin_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/private_pin_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/call_authorization_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/call_authorization_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/user_avatar_images.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/user_avatar_images.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/notifications/reaction_settings_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/settings/favorite_reaction_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/settings/favorite_reaction_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/notifications/activity_notifications.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/notifications/activity_notifications.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/notification_activity_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/notification_activity_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/secondary_sign_in_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/secondary_sign_in_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/account_sign_out_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/account_sign_out_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/text_outbox_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/text_outbox_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/photo_album_outbox_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/photo_album_outbox_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/owned_conversations_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/owned_conversations_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/contact_selection_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/contact_selection_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/gif_runtime_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/gif_runtime_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/media/video_details_probe.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/media/video_details_probe.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/account_recovery_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/account_recovery_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/retained_accounts_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/retained_accounts_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/accounts/account_registry.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/notifications/reaction_settings_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/reaction_settings_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/favorite_reaction_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/favorite_reaction_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/reaction_settings_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/interface_scale_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/interface_scale_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/call_message_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/call_message_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/message_deletion_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/message_deletion_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/call_history_workflow_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/call_history_workflow_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/conversation_calls_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/conversation_calls_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/stars_history_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/stars_history_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/personal_channel_card.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/personal_channel_card.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/profile_stories_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/profile_stories_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/profile_story_management_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/profile_story_management_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/channel_creation_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/channel_creation_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_video_note_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_video_note_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_photo_album_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_photo_album_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/business_bots_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/business_bots_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_photo_batch_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_photo_batch_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_voice_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/template_voice_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_stories_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_stories_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_media.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_media.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_video_thumbnails.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_video_thumbnails.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_album_members_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_album_members_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_collections_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_collections_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_albums_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/profile/profile_story_albums_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/sharing/link_sharing_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/sharing/link_sharing_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/sharing/story_album_sharing_controller.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/sharing/story_album_sharing_controller.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/business_link_sharing_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/invitation_link_sharing_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/invitation_link_sharing_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/business_link_sharing_smoke.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/story_album_sharing_smoke.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/app_desktop/tests/story_album_sharing_smoke.h"
)
if(WIN32)
    add_executable(app_desktop_preview WIN32 "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/preview_launcher.cpp")
endif()
if(WIN32)
    set(TELEGRAM_DESKTOP_APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/icon256.ico")
    configure_file(app_desktop/assets/application/windows_icon.rc.in
        "${CMAKE_CURRENT_BINARY_DIR}/desktop_application_icon.rc" @ONLY)
    target_sources(app_desktop PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/desktop_application_icon.rc")
    target_sources(app_desktop_preview PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/desktop_application_icon.rc")
endif()
add_library(chat_desktop_settings_search STATIC
    app_desktop/settings/native_settings_search_index.h
    app_desktop/settings/native_settings_search_index.cpp)
target_include_directories(chat_desktop_settings_search PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(chat_desktop_settings_search PUBLIC chat_client_text Qt6::Core)
target_compile_features(chat_desktop_settings_search PUBLIC cxx_std_20)
target_link_libraries(app_desktop PRIVATE chat_desktop_settings_search)
add_executable(settings_search_index_test app_desktop/tests/settings_search_index_test.cpp)
target_link_libraries(settings_search_index_test PRIVATE chat_desktop_settings_search)

add_library(chat_desktop_downloads STATIC
    app_desktop/downloads/native_downloads_pane.cpp app_desktop/downloads/native_downloads_pane.h)
target_include_directories(chat_desktop_downloads PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(chat_desktop_downloads PUBLIC chat_client_downloads Qt6::Widgets)
target_compile_features(chat_desktop_downloads PUBLIC cxx_std_20)
target_link_libraries(app_desktop PRIVATE chat_client_downloads chat_desktop_downloads chat_client_exports chat_client_files)
target_link_libraries(app_desktop PRIVATE client_qrcode)
include("${CMAKE_CURRENT_LIST_DIR}/DesktopLocalPasscode.cmake")
# Retain existing legal-resource aliases after moving the source library.
qt_add_resources(app_desktop desktop_qrcode_legal PREFIX "/native/qrcodegen"
    BASE "${PROJECT_SOURCE_DIR}/third_party/qrcodegen"
    FILES "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/LICENSE-MIT.txt"
          "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/provenance.json")

qt_add_resources(app_desktop desktop_document_assets PREFIX "/application/documents"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/documents"
    FILES app_desktop/assets/application/documents/history_file_document.png
          app_desktop/assets/application/documents/history_file_document@2x.png
          app_desktop/assets/application/documents/history_file_document@3x.png
          app_desktop/assets/application/documents/manifest.json)

qt_add_resources(app_desktop desktop_image_saved_assets PREFIX "/application/media_saved"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/media_saved"
    FILES app_desktop/assets/application/media_saved/save_check.png
          app_desktop/assets/application/media_saved/save_check@2x.png
          app_desktop/assets/application/media_saved/save_check@3x.png
          app_desktop/assets/application/media_saved/manifest.json)

file(GLOB_RECURSE TELEGRAM_DOWNLOAD_UI_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/downloads/*")
qt_add_resources(app_desktop desktop_download_ui_assets PREFIX "/downloads"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/downloads"
    FILES ${TELEGRAM_DOWNLOAD_UI_ASSETS})
file(GLOB_RECURSE TELEGRAM_SECURITY_ASSETS CONFIGURE_DEPENDS
    app_desktop/assets/application/security/*.png
    app_desktop/assets/application/security/*.json
    app_desktop/assets/application/security/*.tgs)
qt_add_resources(app_desktop desktop_application_assets PREFIX "/application"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application"
    FILES app_desktop/assets/application/logo_256.png
          app_desktop/assets/application/logo_256_no_margin.png
          app_desktop/assets/application/tray_monochrome.svg
          ${TELEGRAM_SECURITY_ASSETS})
find_package(Qt6 REQUIRED COMPONENTS Svg)
target_sources(app_desktop PRIVATE
    app_desktop/security/local_passcode_view.h app_desktop/security/local_passcode_view.cpp
    app_desktop/tests/local_passcode_windows_smoke.h app_desktop/tests/local_passcode_windows_smoke.cpp
    app_desktop/tests/user_names_ui_smoke.h app_desktop/tests/user_names_ui_smoke.cpp
    app_desktop/archive/native_archive_header.cpp app_desktop/archive/native_archive_header.h
    app_desktop/archive/archive_search_controller.cpp app_desktop/archive/archive_search_controller.h
    app_desktop/tests/archive_search_ui_smoke.cpp app_desktop/tests/archive_search_ui_smoke.h
    app_desktop/prepared_archive.cpp app_desktop/prepared_archive.h
    app_desktop/desktop_chat_export.cpp app_desktop/desktop_chat_export.h
    app_desktop/desktop_animation_policy.cpp app_desktop/desktop_animation_policy.h
    app_desktop/native_typing.cpp app_desktop/native_typing.h
    app_desktop/native_media_layout.cpp app_desktop/native_media_layout.h
    app_desktop/desktop_assets.cpp app_desktop/desktop_assets.h
    app_desktop/desktop_peer_qr.cpp app_desktop/desktop_peer_qr.h
    app_desktop/desktop_profile_header.cpp app_desktop/desktop_profile_header.h
    app_desktop/desktop_stories_viewer.cpp app_desktop/desktop_stories_viewer.h
    app_desktop/desktop_story_media.cpp app_desktop/desktop_story_media.h
    app_desktop/desktop_story_loading.cpp app_desktop/desktop_story_loading.h
    app_desktop/desktop_media_playback.cpp app_desktop/desktop_media_playback.h
    app_desktop/desktop_media_timestamps.cpp app_desktop/desktop_media_timestamps.h
    app_desktop/desktop_auto_download.cpp app_desktop/desktop_auto_download.h
    app_desktop/desktop_premium.cpp app_desktop/desktop_premium.h
    app_desktop/desktop_stars.cpp app_desktop/desktop_stars.h
    app_desktop/desktop_keys_legend.cpp app_desktop/desktop_keys_legend.h
    app_desktop/desktop_business.cpp app_desktop/desktop_business.h
    app_desktop/desktop_media_pip.cpp app_desktop/desktop_media_pip.h
    app_desktop/desktop_story_media_controls.cpp app_desktop/desktop_story_media_controls.h
    app_desktop/desktop_short_info.cpp app_desktop/desktop_short_info.h
    app_desktop/desktop_qr_export.cpp app_desktop/desktop_qr_export.h
    app_desktop/native_panel_animation.cpp app_desktop/native_panel_animation.h
    app_desktop/desktop_widgets.cpp app_desktop/desktop_widgets.h
    app_desktop/emoji/native_gif_panel.cpp app_desktop/emoji/native_gif_panel.h
    app_desktop/media/native_gif_playback.cpp app_desktop/media/native_gif_playback.h
    app_desktop/media/native_attachment_fetch.cpp app_desktop/media/native_attachment_fetch.h
    app_desktop/media/native_photo_preparation.cpp app_desktop/media/native_photo_preparation.h
    app_desktop/media/native_file_card.cpp app_desktop/media/native_file_card.h
    app_desktop/media/native_attachment_content.cpp app_desktop/media/native_attachment_content.h
    app_desktop/media/native_photo_content.cpp app_desktop/media/native_photo_content.h
    app_desktop/emoji/native_sticker_panel.cpp app_desktop/emoji/native_sticker_panel.h
    app_desktop/emoji/native_emoji_status_media.cpp app_desktop/emoji/native_emoji_status_media.h
    app_desktop/tests/real_emoji_status_workflow.cpp app_desktop/tests/real_emoji_status_workflow.h
    app_desktop/settings/native_download_path_pane.cpp app_desktop/settings/native_download_path_pane.h
    app_desktop/tests/download_path_smoke.cpp app_desktop/tests/download_path_smoke.h
    app_desktop/tests/download_storage_smoke.cpp app_desktop/tests/download_storage_smoke.h
    app_desktop/tests/viewer_download_smoke.cpp app_desktop/tests/viewer_download_smoke.h
    app_desktop/media/native_image_saved_toast.cpp app_desktop/media/native_image_saved_toast.h
    app_desktop/settings/native_file_open_confirmations_pane.cpp app_desktop/settings/native_file_open_confirmations_pane.h
    app_desktop/tests/download_history_smoke.cpp app_desktop/tests/download_history_smoke.h
    app_desktop/folders/native_folder_tab.cpp app_desktop/folders/native_folder_tab.h
    app_desktop/tests/folder_badges_smoke.cpp app_desktop/tests/folder_badges_smoke.h
    app_desktop/tests/cache_storage_smoke.cpp app_desktop/tests/cache_storage_smoke.h
    app_desktop/tests/local_download_smoke.cpp app_desktop/tests/local_download_smoke.h
    app_desktop/platform/local_file_actions.cpp app_desktop/platform/local_file_actions.h
    app_desktop/tests/file_open_confirmations_smoke.cpp app_desktop/tests/file_open_confirmations_smoke.h
    app_desktop/tests/sticker_catalog_smoke.cpp app_desktop/tests/sticker_catalog_smoke.h
    app_desktop/tests/real_sticker_workflow.cpp app_desktop/tests/real_sticker_workflow.h
    app_desktop/tests/real_media_workflow.cpp app_desktop/tests/real_media_workflow.h
    app_desktop/tests/media_stash_options_smoke.cpp app_desktop/tests/media_stash_options_smoke.h
    app_desktop/tests/media_sheet_options_smoke.cpp app_desktop/tests/media_sheet_options_smoke.h
    app_desktop/tests/sticker_send_options_smoke.cpp app_desktop/tests/sticker_send_options_smoke.h
    app_desktop/tests/download_tasks_smoke.cpp app_desktop/tests/download_tasks_smoke.h
    app_desktop/tests/real_download_transfer_smoke.cpp app_desktop/tests/real_download_transfer_smoke.h
    app_desktop/exports/native_export_panel.cpp app_desktop/exports/native_export_panel.h
    app_desktop/tests/export_settings_smoke.cpp app_desktop/tests/export_settings_smoke.h
    app_desktop/settings/account_inactivity_pane.h app_desktop/settings/account_inactivity_pane.cpp
    app_desktop/tests/account_inactivity_smoke.h app_desktop/tests/account_inactivity_smoke.cpp
    app_desktop/settings/profile_privacy_rules.h
    app_desktop/tests/profile_privacy_smoke.cpp app_desktop/tests/profile_privacy_smoke.h
    app_desktop/tests/media_summary_smoke.cpp app_desktop/tests/media_summary_smoke.h
    app_desktop/tests/sticker_playback_smoke.cpp app_desktop/tests/sticker_playback_smoke.h
    app_desktop/desktop_rich_text.h
    app_desktop/desktop_rich_message.cpp app_desktop/desktop_rich_message.h
    app_desktop/desktop_message_bubble.h
    app_desktop/native_photo_group.cpp app_desktop/native_photo_group.h
    app_desktop/business_bot_view.cpp app_desktop/business_bot_view.h
    app_desktop/stars_history_view.cpp app_desktop/stars_history_view.h
    app_desktop/business_bot_chat_bar.cpp app_desktop/business_bot_chat_bar.h
    app_desktop/desktop_template_history.cpp app_desktop/desktop_template_history.h
    app_desktop/desktop_rich_markdown.cpp app_desktop/desktop_rich_html.cpp
    app_desktop/preview_backend.cpp app_desktop/preview_backend.h)
qt_add_resources(app_desktop desktop_shared_media_assets
    PREFIX "/application/shared_media"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/shared_media"
    FILES
        app_desktop/assets/application/shared_media/music.png
        app_desktop/assets/application/shared_media/music@2x.png
        app_desktop/assets/application/shared_media/music@3x.png
        app_desktop/assets/application/shared_media/gifs.png
        app_desktop/assets/application/shared_media/gifs@2x.png
        app_desktop/assets/application/shared_media/gifs@3x.png)
qt_add_resources(app_desktop desktop_sticker_assets
    PREFIX "/application/stickers"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/stickers"
    FILES
        app_desktop/assets/application/stickers/favorite.png
        app_desktop/assets/application/stickers/favorite@2x.png
        app_desktop/assets/application/stickers/favorite@3x.png
        app_desktop/assets/application/stickers/unfavorite.png
        app_desktop/assets/application/stickers/unfavorite@2x.png
        app_desktop/assets/application/stickers/unfavorite@3x.png)
target_link_libraries(app_desktop PRIVATE Qt6::Svg chat_client_emoji chat_client_presentation)
target_compile_definitions(app_desktop PRIVATE
    STICKER_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/animation/tests/fixtures")
target_link_libraries(app_desktop PRIVATE chat_client_zlib)
add_executable(app_desktop_animation_policy_test
    app_desktop/desktop_animation_policy.cpp app_desktop/desktop_animation_policy.h
    app_desktop/desktop_animation_policy_test.cpp)
set_target_properties(app_desktop_animation_policy_test PROPERTIES AUTOMOC ON)
target_link_libraries(app_desktop_animation_policy_test PRIVATE Qt6::Core)
target_compile_features(app_desktop_animation_policy_test PRIVATE cxx_std_20)
add_executable(app_desktop_native_typing_test
    app_desktop/native_typing.cpp app_desktop/native_typing.h
    app_desktop/native_typing_test.cpp app_desktop/native_typing_reference_cases.h
    app_desktop/typing_indicator.cpp app_desktop/typing_indicator.h
    app_desktop/desktop_animation_policy.cpp app_desktop/desktop_animation_policy.h)
set_target_properties(app_desktop_native_typing_test PROPERTIES AUTOMOC ON)
target_include_directories(app_desktop_native_typing_test PRIVATE "${PROJECT_SOURCE_DIR}/client/src")
target_link_libraries(app_desktop_native_typing_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
target_compile_features(app_desktop_native_typing_test PRIVATE cxx_std_20)
add_executable(app_desktop_rich_text_test
    app_desktop/desktop_rich_text.h app_desktop/desktop_rich_text_test.cpp
    app_desktop/desktop_rich_markdown.cpp app_desktop/desktop_rich_html.cpp)
target_include_directories(app_desktop_rich_text_test PRIVATE "${PROJECT_SOURCE_DIR}/client/src")
target_link_libraries(app_desktop_rich_text_test PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(app_desktop_rich_text_test PRIVATE cxx_std_20)
add_executable(app_desktop_prepared_archive_test
    app_desktop/prepared_archive.cpp
    app_desktop/prepared_archive_test.cpp)
target_link_libraries(app_desktop_prepared_archive_test PRIVATE chat_client_files Qt6::Core chat_client_zlib)
target_compile_features(app_desktop_prepared_archive_test PRIVATE cxx_std_20)
add_executable(app_desktop_native_media_layout_test
    app_desktop/native_media_layout.cpp app_desktop/native_media_layout_test.cpp)
target_link_libraries(app_desktop_native_media_layout_test PRIVATE Qt6::Core)
target_compile_features(app_desktop_native_media_layout_test PRIVATE cxx_std_20)
target_compile_definitions(app_desktop_native_media_layout_test PRIVATE
    NATIVE_MEDIA_LAYOUT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/native_media_layout_cases.json")
target_sources(app_desktop PRIVATE
    app_desktop/notifications/notification_sound_player.cpp
    app_desktop/notifications/notification_sound_player.h
    app_desktop/notifications/notification_volume_settings.cpp
    app_desktop/notifications/notification_volume_settings.h
    app_desktop/tests/notification_sound_smoke.cpp
    app_desktop/tests/notification_sound_smoke.h
    app_desktop/tests/notification_rules_smoke.cpp
    app_desktop/tests/notification_rules_smoke.h
    app_desktop/tests/notification_tones_smoke.cpp
    app_desktop/tests/notification_tones_smoke.h
    app_desktop/tests/custom_notification_tones_smoke.cpp
    app_desktop/tests/custom_notification_tones_smoke.h
    app_desktop/tests/notification_volume_smoke.cpp
    app_desktop/tests/notification_volume_smoke.h)
add_executable(app_desktop_notification_sound_test
    app_desktop/notifications/notification_volume_settings.cpp
    app_desktop/notifications/notification_sound_player.cpp
    app_desktop/notifications/notification_sound_player_test.cpp)
target_include_directories(app_desktop_notification_sound_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(app_desktop_notification_sound_test PRIVATE Qt6::Core)
target_compile_features(app_desktop_notification_sound_test PRIVATE cxx_std_20)
qt_add_resources(app_desktop_notification_sound_test custom_notification_test_assets
    PREFIX "/test"
    BASE "${PROJECT_SOURCE_DIR}/scripts/fixtures"
    FILES "${PROJECT_SOURCE_DIR}/scripts/fixtures/notification-tone-short.mp3")
foreach(notification_target IN ITEMS app_desktop app_desktop_notification_sound_test)
    qt_add_resources(${notification_target} desktop_notification_assets
        PREFIX "/application/notifications"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/notifications"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/notifications/msg_incoming.mp3")
endforeach()
find_package(Qt6 QUIET COMPONENTS Multimedia)
if(TARGET Qt6::Multimedia)
    target_link_libraries(app_desktop PRIVATE Qt6::Multimedia)
    target_link_libraries(app_desktop_notification_sound_test PRIVATE Qt6::Multimedia)
    target_compile_definitions(app_desktop_notification_sound_test PRIVATE DESKTOP_HAVE_AUDIO_CAPTURE=1)
    target_compile_definitions(app_desktop PRIVATE DESKTOP_HAVE_AUDIO_CAPTURE=1)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/DesktopCalls.cmake")
file(GLOB_RECURSE TELEGRAM_NATIVE_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/native/*")
list(FILTER TELEGRAM_NATIVE_ASSETS EXCLUDE REGEX "\\.(cpp|hpp|inc|cmake)$|/CMakeLists\\.txt$|/tools/")
qt_add_resources(app_desktop desktop_native_assets PREFIX "/native"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/native"
    FILES ${TELEGRAM_NATIVE_ASSETS})
# This744 source catalog is independent of the pinned legacy native bundle.
qt_add_resources(app_desktop desktop_premium_assets PREFIX "/premium"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/premium"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/premium/catalog.json")
file(GLOB_RECURSE TELEGRAM_WALLET_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/wallet/*")
qt_add_resources(app_desktop desktop_wallet_assets PREFIX "/wallet"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/wallet"
    FILES ${TELEGRAM_WALLET_ASSETS})
file(GLOB_RECURSE TELEGRAM_PROFILE_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/profile/*")
qt_add_resources(app_desktop desktop_profile_assets PREFIX "/profile"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/profile"
    FILES ${TELEGRAM_PROFILE_ASSETS})
file(GLOB_RECURSE TELEGRAM_SHORTCUT_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/shortcuts/*")
qt_add_resources(app_desktop desktop_shortcut_assets PREFIX "/shortcuts"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/shortcuts"
    FILES ${TELEGRAM_SHORTCUT_ASSETS})
qt_add_resources(app_desktop desktop_keys_legend_assets PREFIX "/keys_legend"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/keys_legend"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/keys_legend/catalog.json")
file(GLOB TELEGRAM_BUSINESS_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/business/*")
qt_add_resources(app_desktop desktop_business_assets PREFIX "/business"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/business"
    FILES ${TELEGRAM_BUSINESS_ASSETS})
file(GLOB_RECURSE TELEGRAM_CONTROL_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls/*")
qt_add_resources(app_desktop desktop_control_assets PREFIX "/controls"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls"
    FILES ${TELEGRAM_CONTROL_ASSETS})
set(TELEGRAM_LANGUAGE_FONT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/localization/fonts")
qt_add_resources(app_desktop desktop_language_font_assets PREFIX "/localization/fonts"
    BASE "${TELEGRAM_LANGUAGE_FONT_ROOT}"
    FILES
        "${TELEGRAM_LANGUAGE_FONT_ROOT}/NotoSansCJKsc-Regular.otf"
        "${TELEGRAM_LANGUAGE_FONT_ROOT}/OFL.txt"
        "${TELEGRAM_LANGUAGE_FONT_ROOT}/SOURCE.json")
file(GLOB TELEGRAM_PEER_QR_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/peer_qr/*.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/peer_qr/*.tgs")
qt_add_resources(app_desktop desktop_peer_qr_assets PREFIX "/peer_qr"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/peer_qr"
    FILES ${TELEGRAM_PEER_QR_ASSETS})
file(GLOB TELEGRAM_STORY_TOAST_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/story_toasts/*.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/story_toasts/*.tgs")
qt_add_resources(app_desktop desktop_story_toast_assets PREFIX "/story_toasts"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/story_toasts"
    FILES ${TELEGRAM_STORY_TOAST_ASSETS})
# M138: BubbleListView / BubbleMessageModel / BubbleDelegate are
# Q_OBJECT types — AUTOMOC must be on so the build generates the
# moc_*.cpp glue. qt_add_executable does not flip this on by itself
# in every Qt 6 version; explicit set_target_properties is portable.
set_target_properties(app_desktop PROPERTIES
    AUTOMOC ON
)

target_link_libraries(app_desktop
    PRIVATE
        chat_desktop_presentation
        chat_client_storage
        Qt6::Widgets
)
if(WIN32)
    target_link_libraries(app_desktop PRIVATE shell32 advapi32 ole32)
endif()
if(TARGET chat_client_animation)
    target_link_libraries(app_desktop PRIVATE chat_client_animation chat_client_sticker_playback)
endif()

file(GLOB TELEGRAM_INTRO_MASKS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro/*.png")
qt_add_resources(app_desktop desktop_intro_assets
    PREFIX "/intro"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro"
    FILES ${TELEGRAM_INTRO_MASKS}
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro/LICENSE"
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro/NOTICE.md"
)

# macOS .app bundle properties — only fires on real macOS, not iOS.
# Strictly additive: existing target sources / link libraries / Android
# / Windows blocks above stay untouched. `APPLE AND NOT IOS` is the
# canonical CMake test for "macOS host build".
if(APPLE AND NOT TELEGRAM_LIKE_TARGET_IS_IOS)
    set_target_properties(app_desktop PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "Telegram-like"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.example.telegramlike.desktop"
        MACOSX_BUNDLE_BUNDLE_VERSION "0.1.0-dev"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0"
        MACOSX_BUNDLE_COPYRIGHT "Telegram-like Project"
        MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/deploy/macos/Info.plist.in"
    )
endif()

if(MSVC)
    # Qt signal/lambda-heavy desktop UI exceeds the standard COFF section
    # limit in Debug (C1128); retain diagnostics and use big object files.
    target_compile_options(app_desktop PRIVATE /W4 /permissive- /utf-8 /bigobj)
else()
    target_compile_options(app_desktop PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Deploy Qt runtime DLLs + platform plugins next to app_desktop.exe so
# double-click launch works without Qt being on PATH. Disabled with
# -DTELEGRAM_LIKE_SKIP_WINDEPLOYQT=ON for environments that ship via
# scripts/package_windows_desktop.ps1 instead.
if(WIN32 AND NOT TELEGRAM_LIKE_SKIP_WINDEPLOYQT)
    if(TELEGRAM_LIKE_WINDEPLOYQT)
        # windeployqt auto-detects debug vs release from the binary's CRT
        # markers, so we don't pass --debug/--release here — passing the
        # wrong flag set would copy mismatched Qt DLLs.
        add_custom_command(TARGET app_desktop POST_BUILD
            COMMAND "${TELEGRAM_LIKE_WINDEPLOYQT}"
                    --no-translations
                    --no-system-d3d-compiler
                    --no-opengl-sw
                    "$<TARGET_FILE:app_desktop>"
            COMMENT "Deploying Qt runtime next to app_desktop.exe via windeployqt"
            VERBATIM
        )
    else()
        message(STATUS "windeployqt not found; double-click launch will require Qt bin on PATH")
    endif()
endif()

# M113 / M118: macOS analogue of windeployqt — embed the Qt frameworks +
# platform plugins inside app_desktop.app so distribution to non-dev
# Macs doesn't require Homebrew Qt staying at the same path. Wrapped in
# `sh -c "... || true"` so missing optional Qt deps on the host (QtPdf,
# QtSvg, QtVirtualKeyboard, libwebp, libsharpyuv, libbrotlicommon when
# Homebrew installs only `qt` without `qt6-svg` / `webp` / etc.) don't
# fail the build — the bundle is still produced and runnable when Qt is
# on the runtime path. Skip the step entirely with
# -DTELEGRAM_LIKE_SKIP_MACDEPLOYQT=ON for CI runs that prefer the
# explicit "Qt stays on PATH" contract.
if(APPLE AND NOT TELEGRAM_LIKE_TARGET_IS_IOS AND NOT TELEGRAM_LIKE_SKIP_MACDEPLOYQT)
    if(TELEGRAM_LIKE_MACDEPLOYQT)
        add_custom_command(TARGET app_desktop POST_BUILD
            COMMAND sh -c
                "'${TELEGRAM_LIKE_MACDEPLOYQT}' '$<TARGET_BUNDLE_DIR:app_desktop>' || echo '[telegram-like] WARN: macdeployqt failed for app_desktop.app -- bundle will need Qt on PATH'"
            COMMENT "Embedding Qt frameworks into app_desktop.app via macdeployqt"
        )
    else()
        message(STATUS "macdeployqt not found; app_desktop.app will require Qt on the runtime path")
    endif()
endif()

target_sources(app_desktop PRIVATE
    app_desktop/history/message_anchor_navigator.cpp
    app_desktop/history/message_anchor_navigator.h
    app_desktop/tests/message_anchor_smoke.cpp
    app_desktop/tests/message_anchor_smoke.h)
add_executable(message_anchor_navigator_test
    app_desktop/history/message_anchor_navigator.cpp
    app_desktop/history/message_anchor_navigator_test.cpp)
target_include_directories(message_anchor_navigator_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(message_anchor_navigator_test PRIVATE Qt6::Core)
target_compile_features(message_anchor_navigator_test PRIVATE cxx_std_20)

target_sources(app_desktop PRIVATE
    app_desktop/tests/session_end_smoke.cpp
    app_desktop/tests/session_end_smoke.h)

target_sources(app_desktop PRIVATE
    app_desktop/tests/preview_document_media_test.cpp
    app_desktop/tests/preview_document_media_test.h)

target_sources(app_desktop PRIVATE
    app_desktop/tests/support_chat_smoke.cpp
    app_desktop/tests/support_chat_smoke.h)

target_sources(app_desktop PRIVATE
    app_desktop/tests/scheduled_snapshot_smoke.cpp
    app_desktop/tests/scheduled_snapshot_smoke.h)

target_sources(app_desktop PRIVATE
    app_desktop/contacts/contact_selection.cpp
    app_desktop/contacts/contact_selection.h)
target_sources(app_desktop PRIVATE
    app_desktop/contacts/contact_updates_controller.cpp
    app_desktop/contacts/contact_updates_controller.h
    app_desktop/contacts/contact_presence_controller.cpp
    app_desktop/contacts/contact_presence_controller.h
    app_desktop/tests/contact_updates_smoke.cpp
    app_desktop/tests/contact_updates_smoke.h)
add_executable(contact_presence_controller_test
    app_desktop/contacts/contact_presence_controller.cpp
    app_desktop/tests/contact_presence_controller_test.cpp)
target_include_directories(contact_presence_controller_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(contact_presence_controller_test PRIVATE Qt6::Widgets client_core)
target_compile_features(contact_presence_controller_test PRIVATE cxx_std_20)

add_executable(contact_updates_controller_test
    app_desktop/contacts/contact_updates_controller.cpp
    app_desktop/tests/contact_updates_controller_test.cpp)
target_include_directories(contact_updates_controller_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(contact_updates_controller_test PRIVATE Qt6::Core client_core)
target_compile_features(contact_updates_controller_test PRIVATE cxx_std_20)

add_executable(contact_selection_widget_test
    app_desktop/contacts/contact_selection.cpp
    app_desktop/tests/contact_selection_widget_test.cpp)
target_include_directories(contact_selection_widget_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(contact_selection_widget_test PRIVATE Qt6::Widgets)
target_compile_features(contact_selection_widget_test PRIVATE cxx_std_20)

include("${CMAKE_CURRENT_LIST_DIR}/DesktopAccountCache.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/DesktopProxyConnections.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/DesktopAccountSessions.cmake")

if(TARGET Qt6::Multimedia)
    add_executable(video_details_probe_test
        app_desktop/media/video_details_probe.cpp
        app_desktop/tests/video_details_probe_test.cpp
        files/prepared_file_content.cpp)
    target_include_directories(video_details_probe_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(video_details_probe_test PRIVATE DESKTOP_HAVE_AUDIO_CAPTURE=1)
    target_compile_features(video_details_probe_test PRIVATE cxx_std_20)
    target_link_libraries(video_details_probe_test PRIVATE Qt6::Widgets Qt6::Multimedia)
endif()

target_sources(app_desktop PRIVATE
    app_desktop/tests/recurring_schedule_smoke.cpp
    app_desktop/tests/recurring_schedule_smoke.h)

target_sources(app_desktop PRIVATE
    app_desktop/saved_messages/saved_groups_controller.cpp
    app_desktop/saved_messages/saved_groups_controller.h)
add_executable(saved_groups_controller_test
    app_desktop/saved_messages/saved_groups_controller.cpp
    app_desktop/tests/saved_groups_controller_test.cpp)
target_include_directories(saved_groups_controller_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(saved_groups_controller_test PRIVATE Qt6::Core client_core)
target_compile_features(saved_groups_controller_test PRIVATE cxx_std_20)

target_sources(app_desktop PRIVATE
    app_desktop/saved_messages/saved_groups_widgets.cpp
    app_desktop/tests/pinned_messages_smoke.cpp
    app_desktop/tests/pinned_messages_smoke.h
    app_desktop/history/pinned_messages_widgets.cpp
    app_desktop/history/pinned_messages_widgets.h
    app_desktop/saved_messages/saved_groups_widgets.h
    app_desktop/tests/saved_groups_smoke.cpp
    app_desktop/tests/saved_groups_smoke.h)

target_sources(app_desktop PRIVATE
    app_desktop/contacts/contact_sections.cpp
    app_desktop/contacts/contact_sections.h)
add_executable(contact_sections_widget_test
    app_desktop/contacts/contact_sections.cpp
    app_desktop/contacts/contact_selection.cpp
    app_desktop/tests/contact_sections_widget_test.cpp)
target_include_directories(contact_sections_widget_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(contact_sections_widget_test PRIVATE Qt6::Widgets client_core)
target_compile_features(contact_sections_widget_test PRIVATE cxx_std_20)

target_sources(app_desktop PRIVATE
    app_desktop/contacts/contact_stories.cpp
    app_desktop/contacts/contact_stories.h
    app_desktop/tests/contact_stories_smoke.cpp
    app_desktop/tests/contact_stories_smoke.h)
add_executable(contact_stories_test
    app_desktop/contacts/contact_stories.cpp
    app_desktop/tests/contact_stories_test.cpp)
target_include_directories(contact_stories_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(contact_stories_test PRIVATE Qt6::Widgets client_core)
target_compile_features(contact_stories_test PRIVATE cxx_std_20)

target_sources(app_desktop PRIVATE
    app_desktop/stories/story_playback_controller.cpp
    app_desktop/stories/story_playback_controller.h)

target_sources(app_desktop PRIVATE
    app_desktop/tests/photo_album_forward_smoke.cpp
    app_desktop/tests/photo_album_forward_smoke.h
    app_desktop/tests/photo_album_forward_batch_smoke.cpp
    app_desktop/tests/photo_album_forward_batch_smoke.h)

target_sources(app_desktop PRIVATE
    app_desktop/join_requests_controller.cpp
    app_desktop/join_requests_controller.h
)

target_sources(app_desktop PRIVATE
    app_desktop/tests/join_requests_smoke.cpp
    app_desktop/tests/join_requests_smoke.h
)
