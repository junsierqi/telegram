cmake_minimum_required(VERSION 3.22)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(client_core LANGUAGES CXX)
endif()

set(core_sources "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_library(client_core STATIC
    "${core_sources}/contacts/vcard.cpp"
    "${core_sources}/contacts/vcard.h"
    "${core_sources}/stories/story_state.cpp"
    "${core_sources}/stories/story_state.h"
    "${core_sources}/app/application.cpp"
    "${core_sources}/app/app_shell.cpp"
    "${core_sources}/accounts/account_session.h"
    "${core_sources}/accounts/account_session.cpp"
    "${core_sources}/sync/read_acknowledgement_queue.cpp"
    "${core_sources}/sync/read_acknowledgement_queue.h"
    "${core_sources}/chat/mark_all_read.cpp"
    "${core_sources}/chat/mark_all_read.h"
    "${core_sources}/chat/chat_store.cpp"
    "${core_sources}/chat/chat_store.h"
    "${core_sources}/chat/pinned_messages.h"
    "${core_sources}/chat/pinned_messages.cpp"
    "${core_sources}/folders/chat_folder_membership.h"
    "${core_sources}/folders/chat_folder_membership.cpp"
    "${core_sources}/transfers/attachment_download.h"
    "${core_sources}/transfers/attachment_download.cpp"
    "${core_sources}/notifications/activity_state.cpp"
    "${core_sources}/notifications/activity_state.h"
    "${core_sources}/notifications/notification_policy.h"
    "${core_sources}/notifications/notification_policy.cpp"
    "${core_sources}/calls/call_transition.cpp"
    "${core_sources}/calls/call_transition.h"
    "${core_sources}/calls/push_to_talk.h"
    "${core_sources}/media/gif_catalog.cpp"
    "${core_sources}/media/photo_item.cpp"
    "${core_sources}/media/attachment_item.cpp"
    "${core_sources}/media/attachment_item.h"
    "${core_sources}/media/gif_catalog.h"
    "${core_sources}/media/sticker_catalog.cpp"
    "${core_sources}/media/sticker_catalog.h"
    "${core_sources}/media/document_media.h"
    "${core_sources}/remote_control/remote_session_controller.cpp"
    "${core_sources}/net/socket_error.cpp"
    "${core_sources}/net/socket_subsystem.cpp"
    "${core_sources}/net/proxy_settings.h"
    "${core_sources}/net/proxy_connection.h"
    "${core_sources}/net/proxy_connection.cpp"
    "${core_sources}/net/tcp_line_client.cpp"
    "${core_sources}/net/posix_tls_stream.cpp"
    "${core_sources}/transport/control_plane_client.cpp"
    "${core_sources}/transport/business_bot_codec.cpp"
    "${core_sources}/transport/business_bot_codec.h"
    "${core_sources}/transport/message_media_read.cpp"
    "${core_sources}/transport/message_mentions.cpp"
    "${core_sources}/transport/message_mentions.h"
    "${core_sources}/chat/message_mentions.cpp"
    "${core_sources}/chat/message_mentions.h"
    "${core_sources}/transport/message_media_read.h"
    "${core_sources}/transport/document_media_codec.cpp"
    "${core_sources}/transport/document_media_codec.h"
    "${core_sources}/transport/json_value.cpp"
    "${core_sources}/transport/language_pack_client.cpp"
    "${core_sources}/transport/favorite_reaction_client.cpp"
    "${core_sources}/backend/favorite_reaction.h"
    "${core_sources}/localization/language_pack.cpp"
    "${core_sources}/localization/language_pack.h"
    "${core_sources}/transport/conversation_unread_state.h"
    "${core_sources}/transport/conversation_unread_state.cpp"
    "${core_sources}/transport/conversation_preferences_state.h"
    "${core_sources}/transport/conversation_preferences_state.cpp"
    "${core_sources}/transport/request_messages.cpp"
    "${core_sources}/transport/response_messages.cpp"
    "${core_sources}/transport/session_gateway_client.cpp"
    "${core_sources}/transport/udp_media_probe.cpp"
    "${core_sources}/transport/udp_frame_stream.cpp"
)

target_include_directories(client_core PUBLIC
    "${core_sources}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shared/include"
)
target_compile_features(client_core PUBLIC cxx_std_20)
set_target_properties(client_core PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)

find_package(Threads REQUIRED)
target_link_libraries(client_core PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(client_core PUBLIC ws2_32 secur32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    find_package(OpenSSL 3 REQUIRED)
    target_compile_definitions(client_core PRIVATE TELEGRAM_OPENSSL_TLS=1)
    target_link_libraries(client_core PRIVATE OpenSSL::SSL OpenSSL::Crypto)
    add_executable(portable_tls_test "${core_sources}/net/portable_tls_test.cpp")
    target_link_libraries(portable_tls_test PRIVATE client_core)
endif()

if(MSVC)
    target_compile_options(client_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(client_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Portable optional audio processing remains separate from the protocol core.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../audio" "${CMAKE_CURRENT_BINARY_DIR}/audio")

add_executable(proxy_transport_test "${core_sources}/net/proxy_transport_test.cpp")
target_link_libraries(proxy_transport_test PRIVATE client_core)

add_executable(attachment_download_test "${core_sources}/transfers/attachment_download_test.cpp")
target_link_libraries(attachment_download_test PRIVATE client_core)

add_executable(push_to_talk_test "${core_sources}/calls/push_to_talk_test.cpp")
target_link_libraries(push_to_talk_test PRIVATE client_core)

add_executable(call_history_groups_test "${core_sources}/calls/call_history_groups_test.cpp")
target_link_libraries(call_history_groups_test PRIVATE client_core)

add_executable(text_outbox_test "${core_sources}/chat/text_outbox_test.cpp")
target_link_libraries(text_outbox_test PRIVATE client_core)

add_executable(recurring_schedule_test "${core_sources}/transport/recurring_schedule_test.cpp")
target_link_libraries(recurring_schedule_test PRIVATE client_core)

add_executable(snapshot_read_state_test "${core_sources}/sync/snapshot_read_state_test.cpp")
target_link_libraries(snapshot_read_state_test PRIVATE client_core)

add_executable(contact_updates_test "${core_sources}/transport/contact_updates_test.cpp")
target_link_libraries(contact_updates_test PRIVATE client_core)

add_executable(contact_selection_test "${core_sources}/transport/contact_selection_test.cpp")
target_link_libraries(contact_selection_test PRIVATE client_core)

add_executable(text_send_operation_test "${core_sources}/transport/text_send_operation_test.cpp")
target_link_libraries(text_send_operation_test PRIVATE client_core)

add_executable(attachment_send_policy_test "${core_sources}/transport/attachment_send_policy_test.cpp")
target_link_libraries(attachment_send_policy_test PRIVATE client_core)

add_executable(attachment_send_once_test "${core_sources}/transport/attachment_send_once_test.cpp")
target_link_libraries(attachment_send_once_test PRIVATE client_core)

add_executable(mutation_request_cache_test "${core_sources}/transport/mutation_request_cache_test.cpp")
target_link_libraries(mutation_request_cache_test PRIVATE client_core)

if(NOT CMAKE_CROSSCOMPILING)
    add_executable(message_deletion_test "${core_sources}/chat/message_deletion_test.cpp")
    target_link_libraries(message_deletion_test PRIVATE client_core)
    add_executable(message_forward_test "${core_sources}/transport/message_forward_test.cpp")
    target_link_libraries(message_forward_test PRIVATE client_core)
endif()

add_executable(notification_actor_policy_test "${core_sources}/transport/notification_actor_policy_test.cpp")
target_link_libraries(notification_actor_policy_test PRIVATE client_core)

add_executable(pin_action_store_test "${core_sources}/chat/pin_action_store_test.cpp")
target_link_libraries(pin_action_store_test PRIVATE client_core)

add_executable(group_pin_notify_test "${core_sources}/transport/group_pin_notify_test.cpp")
target_link_libraries(group_pin_notify_test PRIVATE client_core)

add_executable(pinned_messages_test "${core_sources}/chat/pinned_messages_test.cpp")
target_link_libraries(pinned_messages_test PRIVATE client_core)

add_executable(message_pin_scope_test "${core_sources}/transport/message_pin_scope_test.cpp")
target_link_libraries(message_pin_scope_test PRIVATE client_core)

add_executable(session_call_settings_test "${core_sources}/transport/session_call_settings_test.cpp")
target_link_libraries(session_call_settings_test PRIVATE client_core)

add_executable(language_pack_sdk_test "${core_sources}/transport/language_pack_test.cpp")
target_link_libraries(language_pack_sdk_test PRIVATE client_core)

add_executable(call_message_test "${core_sources}/calls/call_message_test.cpp")
target_link_libraries(call_message_test PRIVATE client_core)

add_executable(support_chat_test "${core_sources}/chat/support_chat_test.cpp")
target_link_libraries(support_chat_test PRIVATE client_core)

add_executable(service_commands_test "${core_sources}/chat/service_commands_test.cpp")
target_link_libraries(service_commands_test PRIVATE client_core)

add_executable(notification_rules_test "${core_sources}/chat/notification_rules_test.cpp")

target_link_libraries(notification_rules_test PRIVATE client_core)

add_executable(session_end_test "${core_sources}/chat/session_end_test.cpp")
target_link_libraries(session_end_test PRIVATE client_core)

add_executable(session_resume_test "${core_sources}/chat/session_resume_test.cpp")
target_link_libraries(session_resume_test PRIVATE client_core)

add_executable(notification_activity_test "${core_sources}/chat/notification_activity_test.cpp")
target_link_libraries(notification_activity_test PRIVATE client_core)

add_executable(reaction_notifications_test "${core_sources}/chat/reaction_notifications_test.cpp")
target_link_libraries(reaction_notifications_test PRIVATE client_core)

add_executable(notification_tones_test "${core_sources}/chat/notification_tones_test.cpp")

target_link_libraries(notification_tones_test PRIVATE client_core)

add_executable(attachment_comment_test "${core_sources}/chat/attachment_comment_test.cpp")
target_link_libraries(attachment_comment_test PRIVATE client_core)

add_executable(chat_store_view_test "${core_sources}/chat/chat_store_view_test.cpp")
target_link_libraries(chat_store_view_test PRIVATE client_core)

add_executable(local_drafts_test "${core_sources}/chat/local_drafts_test.cpp")
target_link_libraries(local_drafts_test PRIVATE client_core)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_executable(message_send_options_test "${core_sources}/chat/message_send_options_test.cpp")
    target_link_libraries(message_send_options_test PRIVATE client_core)
endif()

add_executable(push_subscriptions_test "${core_sources}/transport/push_subscriptions_test.cpp")
target_link_libraries(push_subscriptions_test PRIVATE client_core)

add_executable(archive_search_test "${core_sources}/transport/archive_search_test.cpp")

target_link_libraries(archive_search_test PRIVATE client_core)

add_executable(read_acknowledgement_queue_test "${core_sources}/sync/read_acknowledgement_queue_test.cpp")
target_link_libraries(read_acknowledgement_queue_test PRIVATE client_core)

add_executable(chat_folder_membership_test "${core_sources}/folders/chat_folder_membership_test.cpp")
target_link_libraries(chat_folder_membership_test PRIVATE client_core)

add_executable(conversation_preferences_test "${core_sources}/chat/conversation_preferences_test.cpp")

target_link_libraries(conversation_preferences_test PRIVATE client_core)

add_executable(account_session_test "${core_sources}/accounts/account_session_test.cpp")
target_link_libraries(account_session_test PRIVATE client_core)

add_executable(user_names_test "${core_sources}/chat/user_names_test.cpp")
target_link_libraries(user_names_test PRIVATE client_core)

add_executable(notification_policy_test "${core_sources}/notifications/notification_policy_test.cpp")
target_link_libraries(notification_policy_test PRIVATE client_core)

add_executable(story_feed_updates_test "${core_sources}/transport/story_feed_updates_test.cpp")
target_link_libraries(story_feed_updates_test PRIVATE client_core)

add_executable(story_state_test "${core_sources}/stories/story_state_test.cpp")
target_link_libraries(story_state_test PRIVATE client_core)

add_executable(story_read_state_test "${core_sources}/transport/story_read_state_test.cpp")
target_link_libraries(story_read_state_test PRIVATE client_core)

add_executable(story_management_test "${core_sources}/transport/story_management_test.cpp")
target_link_libraries(story_management_test PRIVATE client_core)

add_executable(business_links_test "${core_sources}/transport/business_links_test.cpp")
target_link_libraries(business_links_test PRIVATE client_core)

add_executable(story_albums_test "${core_sources}/transport/story_albums_test.cpp")
target_link_libraries(story_albums_test PRIVATE client_core)

add_executable(conversation_calls_test "${core_sources}/transport/conversation_calls_test.cpp")
target_link_libraries(conversation_calls_test PRIVATE client_core)

add_executable(message_media_read_test "${core_sources}/transport/message_media_read_test.cpp")
target_link_libraries(message_media_read_test PRIVATE client_core)

add_executable(message_mentions_test "${core_sources}/chat/message_mentions_test.cpp")
target_link_libraries(message_mentions_test PRIVATE client_core)
add_executable(message_mentions_transport_test "${core_sources}/transport/message_mentions_test.cpp")
target_link_libraries(message_mentions_transport_test PRIVATE client_core)

add_executable(user_avatar_test "${core_sources}/transport/user_avatar_test.cpp")
target_link_libraries(user_avatar_test PRIVATE client_core)

add_executable(contact_vcard_test "${core_sources}/contacts/vcard_test.cpp")
target_link_libraries(contact_vcard_test PRIVATE client_core)

add_executable(contact_details_test "${core_sources}/transport/contact_details_test.cpp")
target_link_libraries(contact_details_test PRIVATE client_core)

add_executable(mark_all_read_test "${core_sources}/chat/mark_all_read_test.cpp")
target_link_libraries(mark_all_read_test PRIVATE client_core)

add_executable(emoji_status_effects_sdk_test "${core_sources}/transport/emoji_status_effects_test.cpp")
target_link_libraries(emoji_status_effects_sdk_test PRIVATE client_core)

add_executable(emoji_status_collectibles_sdk_test "${core_sources}/transport/emoji_status_collectibles_test.cpp")
target_link_libraries(emoji_status_collectibles_sdk_test PRIVATE client_core)

add_executable(primary_invite_sdk_test "${core_sources}/transport/primary_invite_test.cpp")
target_link_libraries(primary_invite_sdk_test PRIVATE client_core)

add_executable(template_voice_sdk_test "${core_sources}/transport/template_voice_test.cpp")
target_link_libraries(template_voice_sdk_test PRIVATE client_core)
add_executable(template_video_note_sdk_test "${core_sources}/transport/template_video_note_test.cpp")
target_link_libraries(template_video_note_sdk_test PRIVATE client_core)

add_executable(template_photo_batch_sdk_test "${core_sources}/transport/template_photo_batch_test.cpp")
target_link_libraries(template_photo_batch_sdk_test PRIVATE client_core)

add_executable(template_photo_album_sdk_test "${core_sources}/transport/template_photo_album_test.cpp")
target_link_libraries(template_photo_album_sdk_test PRIVATE client_core)

add_executable(quick_reply_late_ack_sdk_test "${core_sources}/transport/quick_reply_late_ack_test.cpp")
target_link_libraries(quick_reply_late_ack_sdk_test PRIVATE client_core)

add_executable(media_group_test "${core_sources}/chat/media_group_test.cpp")
target_link_libraries(media_group_test PRIVATE client_core)

add_executable(business_bots_sdk_test "${core_sources}/transport/business_bots_test.cpp")
target_link_libraries(business_bots_sdk_test PRIVATE client_core)

add_executable(business_bot_chats_sdk_test "${core_sources}/transport/business_bot_chats_test.cpp")
target_link_libraries(business_bot_chats_sdk_test PRIVATE client_core)

add_executable(business_bot_execution_sdk_test "${core_sources}/transport/business_bot_execution_test.cpp")
target_link_libraries(business_bot_execution_sdk_test PRIVATE client_core)

add_executable(photo_album_send_sdk_test "${core_sources}/transport/photo_album_send_test.cpp")
target_link_libraries(photo_album_send_sdk_test PRIVATE client_core)

add_executable(photo_album_outbox_test "${core_sources}/chat/photo_album_outbox_test.cpp")
target_link_libraries(photo_album_outbox_test PRIVATE client_core)

add_executable(photo_album_forward_sdk_test "${core_sources}/transport/photo_album_forward_test.cpp")
target_link_libraries(photo_album_forward_sdk_test PRIVATE client_core)

add_executable(photo_album_forward_outbox_test "${core_sources}/chat/photo_album_forward_outbox_test.cpp")
target_link_libraries(photo_album_forward_outbox_test PRIVATE client_core)

add_executable(photo_album_forward_comment_test "${core_sources}/chat/photo_album_forward_comment_test.cpp")
target_link_libraries(photo_album_forward_comment_test PRIVATE client_core)

add_executable(message_forward_outbox_test "${core_sources}/chat/message_forward_outbox_test.cpp")
target_link_libraries(message_forward_outbox_test PRIVATE client_core)

add_executable(scheduled_forward_sdk_test "${core_sources}/transport/scheduled_forward_test.cpp")
target_link_libraries(scheduled_forward_sdk_test PRIVATE client_core)

add_executable(stars_history_test "${core_sources}/transport/stars_history_test.cpp")
target_link_libraries(stars_history_test PRIVATE client_core)

add_executable(join_requests_test "${core_sources}/transport/join_requests_test.cpp")
target_link_libraries(join_requests_test PRIVATE client_core)

add_executable(favorite_reaction_sdk_test "${core_sources}/transport/favorite_reaction_test.cpp")
target_link_libraries(favorite_reaction_sdk_test PRIVATE client_core)
