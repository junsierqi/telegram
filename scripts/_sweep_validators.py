"""Run available validate_*.py checks with explicit dependency and evidence routing.

Use --only for selected checks or --plan-json to inspect commands without running
them. Missing dependencies are reported as skips, separately from passing checks.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import signal
import subprocess
import sys
import time
import uuid
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

EXTERNAL_ONLY = {
    "validate_owned_postgres_backup.py",
    "validate_docker_deploy.py",
    "validate_postgres_backup_restore.py",
    "validate_postgres_repository.py",
    "validate_tls_proxy_smoke.py",
}

SOURCE_REFERENCE = {
    "validate_desktop_business_catalog.py",
    "validate_desktop_business_hours.py",
    "validate_desktop_keys_legend.py",
    "validate_desktop_premium_catalog.py",
}

REFERENCE_RENDERER = "validate_desktop_native_typing.py"

ASSET_RENDERER_CONSUMERS = {
    "validate_desktop_business_catalog.py",
    "validate_desktop_business_hours.py",
}

BINARY_ARGUMENTS = {
    "validate_phone_sign_in_sdk.py": "phone_sign_in_test",
    "validate_desktop_phone_sign_in.py": "app_desktop",
    "validate_desktop_proxy_runtime.py": "app_desktop",
    "validate_desktop_story_album_sharing.py": "app_desktop",
    "validate_desktop_business_link_sharing.py": "app_desktop",
    "validate_desktop_invitation_link_sharing.py": "app_desktop",
    "validate_desktop_story_management.py": "app_desktop",
    "validate_desktop_story_archive.py": "app_desktop",
    "validate_desktop_story_recent.py": "app_desktop",
    "validate_desktop_story_albums.py": "app_desktop",
    "validate_proxy_transport.py": "proxy_transport_test",
    "validate_portable_tls.py": "portable_tls_test",
    "validate_desktop_tls_runtime.py": "app_desktop",
    "validate_windows_native_diagnostics.py": "app_desktop",
    "validate_desktop_language_packs.py": "app_desktop",
    "validate_call_replacement.py": "core_service_chain_test",
    "validate_conference_invitation_replacement.py": "core_service_chain_test",
    "validate_conference_replacement.py": "core_service_chain_test",
    "validate_account_session.py": "account_session_test",
    "validate_archive_search.py": "archive_search_test",
    "validate_archive_windows.py": "app_desktop",
    "validate_channel_creation.py": "app_desktop",
    "validate_contact_details_sdk.py": "contact_details_test",
    "validate_contact_selection_sdk.py": "contact_selection_test",
    "validate_core_service_chain.py": "core_service_chain_test",
    "validate_cpp_chat_e2e.py": "app_chat",
    "validate_cpp_remote_session.py": "remote_session_smoke",
    "validate_cpp_tls_client.py": "app_chat",
    "validate_desktop_account_recovery.py": "app_desktop",
    "validate_desktop_account_runtime.py": "app_desktop",
    "validate_desktop_account_sign_out.py": "app_desktop",
    "validate_desktop_business_bot_animation.py": "app_desktop",
    "validate_desktop_business_bot_bio.py": "app_desktop",
    "validate_desktop_business_bot_chats.py": "app_desktop",
    "validate_desktop_business_bot_deletion.py": "app_desktop",
    "validate_desktop_business_bot_deletion_events.py": "app_desktop",
    "validate_desktop_business_bot_edits.py": "app_desktop",
    "validate_desktop_business_bot_execution.py": "app_desktop",
    "validate_desktop_business_bot_files.py": "app_desktop",
    "validate_desktop_business_bot_media.py": "app_desktop",
    "validate_desktop_business_bot_media_deletion_events.py": "app_desktop",
    "validate_desktop_business_bot_media_read.py": "app_desktop",
    "validate_desktop_business_bot_music.py": "app_desktop",
    "validate_desktop_business_bot_name.py": "app_desktop",
    "validate_desktop_business_bot_photo.py": "app_desktop",
    "validate_desktop_business_bot_received_deletion.py": "app_desktop",
    "validate_desktop_business_bot_sticker.py": "app_desktop",
    "validate_desktop_business_bot_username.py": "app_desktop",
    "validate_desktop_business_bot_video.py": "app_desktop",
    "validate_desktop_business_bot_video_note.py": "app_desktop",
    "validate_desktop_business_bot_voice.py": "app_desktop",
    "validate_desktop_business_bots.py": "app_desktop",
    "validate_desktop_cache_storage.py": "app_desktop",
    "validate_desktop_call_authorization.py": "app_desktop",
    "validate_desktop_call_history.py": "app_desktop",
    "validate_desktop_call_messages.py": "app_desktop",
    "validate_desktop_cold_session_end.py": "app_desktop",
    "validate_desktop_contact_selection.py": "app_desktop",
    "validate_desktop_contact_stories.py": "app_desktop",
    "validate_desktop_contact_updates.py": "app_desktop",
    "validate_desktop_conversation_calls.py": "app_desktop",
    "validate_desktop_stars_history.py": "app_desktop",
    "validate_desktop_join_requests.py": "app_desktop",
    "validate_desktop_custom_notification_tones.py": "app_desktop",
    "validate_desktop_custom_status.py": "app_desktop",
    "validate_desktop_download.py": "staged_attachment_download_test",
    "validate_desktop_download_transfer.py": "app_desktop",
    "validate_desktop_folder_badges.py": "app_desktop",
    "validate_desktop_gif_runtime.py": "app_desktop",
    "validate_desktop_group_pins.py": "app_desktop",
    "validate_desktop_gui_smoke.py": "app_desktop",
    "validate_desktop_interface_scale.py": "app_desktop",
    "validate_desktop_message_anchor.py": "app_desktop",
    "validate_desktop_message_deletion.py": "app_desktop",
    "validate_desktop_notification_activity.py": "app_desktop",
    "validate_desktop_notification_rules.py": "app_desktop",
    "validate_desktop_notification_sound.py": "app_desktop",
    "validate_desktop_notification_tones.py": "app_desktop",
    "validate_desktop_notification_volume.py": "app_desktop",
    "validate_desktop_photo_album_forward.py": "app_desktop",
    "validate_desktop_photo_album_forward_batches.py": "app_desktop",
    "validate_desktop_photo_album_outbox.py": "app_desktop",
    "validate_desktop_photo_album_split.py": "app_desktop",
    "validate_desktop_pinned_messages.py": "app_desktop",
    "validate_desktop_prepared_archive.py": "app_desktop_prepared_archive_test",
    "validate_desktop_preview_ui.py": "app_desktop",
    "validate_desktop_private_pins.py": "app_desktop",
    "validate_desktop_profile_names.py": "app_desktop",
    "validate_desktop_reaction_settings.py": "app_desktop",
    "validate_desktop_favorite_reaction.py": "app_desktop",
    "validate_desktop_recurring_schedule.py": "app_desktop",
    "validate_desktop_saved_groups.py": "app_desktop",
    "validate_desktop_scheduled_snapshot.py": "app_desktop",
    "validate_desktop_secondary_sign_in.py": "app_desktop",
    "validate_desktop_smoke.py": "app_desktop",
    "validate_desktop_support_chat.py": "app_desktop",
    "validate_desktop_template_photo_albums.py": "app_desktop",
    "validate_desktop_template_photo_batch.py": "app_desktop",
    "validate_desktop_template_video_note.py": "app_desktop",
    "validate_desktop_template_voice.py": "app_desktop",
    "validate_desktop_text_outbox.py": "app_desktop",
    "validate_desktop_two_client_flow.py": "app_desktop",
    "validate_desktop_ui_workflows.py": "app_desktop",
    "validate_group_pin_notify_sdk.py": "group_pin_notify_test",
    "validate_message_forward_once.py": "message_forward_test",
    "validate_message_forward_outbox.py": "message_forward_outbox_test",
    "validate_message_media_read_sdk.py": "message_media_read_test",
    "validate_message_mentions_sdk.py": "message_mentions_transport_test",
    "validate_message_pin_scope_sdk.py": "message_pin_scope_test",
    "validate_message_pins_sdk.py": "pinned_messages_test",
    "validate_mobile_request_lifecycle.py": "mobile_request_lifecycle_test",
    "validate_preview_document_media.py": "app_desktop",
    "validate_profile_stories.py": "app_desktop",
    "validate_quick_reply_late_ack.py": "quick_reply_late_ack_sdk_test",
    "validate_session_call_settings_sdk.py": "session_call_settings_test",
    "validate_user_avatar_sdk.py": "user_avatar_test",
}


# These consumers can run real Python service checks without a compiled client.
OPTIONAL_BINARY_ARGUMENTS = {
    "validate_stars_history.py": "stars_history_test",
    "validate_join_requests.py": "join_requests_test",
    "validate_story_album_links.py": "story_albums_test",
    "validate_story_album_sharing.py": "story_albums_test",
    "validate_business_link_sharing.py": "business_links_test",
    "validate_business_qr_sharing.py": "business_links_test",
    "validate_invitation_link_sharing.py": "primary_invite_sdk_test",
    "validate_story_pinning.py": "story_management_test",
    "validate_story_album_reorder.py": "story_albums_test",
    "validate_story_management.py": "story_management_test",
    "validate_call_messages.py": "call_message_test",
    "validate_language_packs.py": "language_pack_sdk_test",
    "validate_favorite_reactions.py": "favorite_reaction_sdk_test",
    "validate_notification_tones.py": "notification_tones_test",
    "validate_session_resume.py": "session_resume_test",
    "validate_support_chat.py": "support_chat_test",
    "validate_service_commands.py": "service_commands_test",
    "validate_scheduled_photo_splits.py": "app_desktop",
}

SOURCE_MANIFEST_CONSUMERS = {
    "validate_media_album_uploads.py",
    "validate_scheduled_media_albums.py",
}

# Named baseline variants; their other modes remain separate acceptance cases.
EXTRA_ARGUMENTS = {
    "validate_desktop_favorite_reaction.py": ["--case", "success", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_proxy_runtime.py": ["--expected-qt-version", "6.11.3"],
    "validate_desktop_story_management.py": ["--case", "delete", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_story_archive.py": ["--case", "post", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_story_recent.py": ["--case", "photo", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_story_albums.py": ["--case", "tabs", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_story_album_sharing.py": ["--case", "send", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_business_link_sharing.py": ["--case", "send", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_invitation_link_sharing.py": ["--case", "send", "--storage", "sqlite", "--theme", "light"],
    "validate_desktop_business_bot_media_deletion_events.py": [
        "--media-kind",
        "photo"
    ],
    "validate_desktop_business_bot_media_read.py": [
        "--media-kind",
        "photo"
    ],
    "validate_desktop_custom_status.py": [
        "--theme",
        "light"
    ],
    "validate_desktop_template_video_note.py": [
        "--theme",
        "light"
    ],
    "validate_desktop_template_voice.py": [
        "--theme",
        "light"
    ]
}

# Additional executables use their validators' established option names.
EXECUTABLE_ARGUMENTS = {
    "validate_desktop_language_packs.py": {"--resources-binary": "language_resources_test"},
    "validate_desktop_business_bot_animation.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_bio.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_deletion.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_deletion_events.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_edits.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_execution.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_files.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_media.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_media_deletion_events.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_media_read.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_music.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_name.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_photo.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_received_deletion.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_sticker.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_username.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_video.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_video_note.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_business_bot_voice.py": {"--sdk-binary": "business_bot_execution_sdk_test"},
    "validate_desktop_call_authorization.py": {"--controller-binary": "call_authorization_test"},
    "validate_photo_album_forward_comments.py": {"--core-binary": "photo_album_forward_comment_test"},
    "validate_photo_album_forward_outbox.py": {"--core-binary": "photo_album_forward_outbox_test"},
    "validate_photo_album_outbox.py": {"--core-binary": "photo_album_outbox_test"},
    "validate_recurring_schedule.py": {"--sdk-binary": "recurring_schedule_test"},
    "validate_text_outbox.py": {"--executable": "text_outbox_test"},
    "validate_text_send_sdk.py": {"--executable": "text_send_operation_test"},
}

EVIDENCE_ARGUMENTS = {
    "validate_phone_sign_in_sdk.py": "--evidence-dir",
    "validate_phone_auth_persistence.py": "--evidence-dir",
    "validate_phone_signup.py": "--evidence-dir",
    "validate_desktop_phone_sign_in.py": "--evidence-dir",
    "validate_linux_media_runtime.py": "--evidence-dir",
    "validate_redis_http.py": "--evidence-dir",
    "validate_media_session_authority.py": "--evidence-dir",
    "validate_server_listener_ownership.py": "--evidence-dir",
    "validate_call_fixture_activation.py": "--evidence-dir",
    "validate_desktop_proxy_runtime.py": "--evidence-dir",
    "validate_desktop_preview_ui.py": "--output-dir",
    "validate_business_bot_chats.py": "--evidence-dir",
    "validate_desktop_stars_history.py": "--evidence-dir",
    "validate_desktop_join_requests.py": "--evidence-dir",
    "validate_join_requests.py": "--evidence-dir",
    "validate_sqlite_commit_policy.py": "--evidence-dir",
    "validate_sqlite_runtime.py": "--evidence-dir",
    "validate_story_album_links.py": "--evidence-dir",
    "validate_story_album_sharing.py": "--evidence-dir",
    "validate_business_link_sharing.py": "--evidence-dir",
    "validate_business_qr_sharing.py": "--evidence-dir",
    "validate_invitation_link_sharing.py": "--evidence-dir",
    "validate_desktop_story_album_sharing.py": "--evidence-dir",
    "validate_desktop_business_link_sharing.py": "--evidence-dir",
    "validate_desktop_invitation_link_sharing.py": "--evidence-dir",
    "validate_story_pinning.py": "--evidence-dir",
    "validate_story_management.py": "--evidence-dir",
    "validate_desktop_story_management.py": "--evidence-dir",
    "validate_desktop_story_archive.py": "--evidence-dir",
    "validate_desktop_story_recent.py": "--evidence-dir",
    "validate_desktop_story_albums.py": "--evidence-dir",
    "validate_story_archive.py": "--evidence-dir",
    "validate_story_recent.py": "--evidence-dir",
    "validate_story_album_reorder.py": "--evidence-dir",
    "validate_proxy_transport.py": "--evidence-dir",
    "validate_portable_tls.py": "--evidence-dir",
    "validate_desktop_tls_runtime.py": "--evidence-dir",
    "validate_windows_native_diagnostics.py": "--evidence-dir",
    "validate_desktop_language_packs.py": "--evidence-dir",
    "validate_desktop_favorite_reaction.py": "--evidence-dir",
    "validate_language_packs.py": "--evidence-dir",
    "validate_favorite_reactions.py": "--evidence-dir",
    "validate_archive_windows.py": "--evidence-dir",
    "validate_attachment_draft_policy.py": "--evidence-dir",
    "validate_attachment_fixture_ready.py": "--evidence-dir",
    "validate_attachment_send_once.py": "--evidence-dir",
    "validate_business_bot_animation.py": "--evidence-dir",
    "validate_business_bot_bio.py": "--evidence-dir",
    "validate_business_bot_deletion.py": "--evidence-dir",
    "validate_business_bot_deletion_events.py": "--evidence-dir",
    "validate_business_bot_edits.py": "--evidence-dir",
    "validate_business_bot_execution.py": "--evidence-dir",
    "validate_business_bot_files.py": "--evidence-dir",
    "validate_business_bot_media.py": "--evidence-dir",
    "validate_business_bot_media_deletion_events.py": "--evidence-dir",
    "validate_business_bot_media_read.py": "--evidence-dir",
    "validate_business_bot_music.py": "--evidence-dir",
    "validate_business_bot_name.py": "--evidence-dir",
    "validate_business_bot_photo.py": "--evidence-dir",
    "validate_business_bot_read.py": "--evidence-dir",
    "validate_business_bot_received_deletion.py": "--evidence-dir",
    "validate_business_bot_sticker.py": "--evidence-dir",
    "validate_business_bot_username.py": "--evidence-dir",
    "validate_business_bot_video.py": "--evidence-dir",
    "validate_business_bot_video_note.py": "--evidence-dir",
    "validate_business_bot_voice.py": "--evidence-dir",
    "validate_channel_creation.py": "--evidence-dir",
    "validate_chat_photo_album_forwards.py": "--evidence-dir",
    "validate_chat_photo_albums.py": "--evidence-dir",
    "validate_contact_details_sdk.py": "--evidence-dir",
    "validate_contact_selection_sdk.py": "--evidence-dir",
    "validate_desktop_account_runtime.py": "--evidence-dir",
    "validate_desktop_business_bot_animation.py": "--evidence-dir",
    "validate_desktop_business_bot_bio.py": "--evidence-dir",
    "validate_desktop_business_bot_chats.py": "--evidence-dir",
    "validate_desktop_business_bot_deletion.py": "--evidence-dir",
    "validate_desktop_business_bot_deletion_events.py": "--evidence-dir",
    "validate_desktop_business_bot_edits.py": "--evidence-dir",
    "validate_desktop_business_bot_execution.py": "--evidence-dir",
    "validate_desktop_business_bot_files.py": "--evidence-dir",
    "validate_desktop_business_bot_media.py": "--evidence-dir",
    "validate_desktop_business_bot_media_deletion_events.py": "--evidence-dir",
    "validate_desktop_business_bot_media_read.py": "--evidence-dir",
    "validate_desktop_business_bot_music.py": "--evidence-dir",
    "validate_desktop_business_bot_name.py": "--evidence-dir",
    "validate_desktop_business_bot_photo.py": "--evidence-dir",
    "validate_desktop_business_bot_received_deletion.py": "--evidence-dir",
    "validate_desktop_business_bot_sticker.py": "--evidence-dir",
    "validate_desktop_business_bot_username.py": "--evidence-dir",
    "validate_desktop_business_bot_video.py": "--evidence-dir",
    "validate_desktop_business_bot_video_note.py": "--evidence-dir",
    "validate_desktop_business_bot_voice.py": "--evidence-dir",
    "validate_desktop_business_bots.py": "--evidence-dir",
    "validate_desktop_cache_storage.py": "--evidence-dir",
    "validate_desktop_call_authorization.py": "--evidence-dir",
    "validate_desktop_contact_selection.py": "--evidence-dir",
    "validate_desktop_contact_stories.py": "--evidence-dir",
    "validate_desktop_contact_updates.py": "--evidence-dir",
    "validate_desktop_conversation_calls.py": "--evidence-dir",
    "validate_desktop_custom_status.py": "--evidence-dir",
    "validate_desktop_download.py": "--evidence-dir",
    "validate_desktop_download_transfer.py": "--evidence-dir",
    "validate_desktop_folder_badges.py": "--evidence-dir",
    "validate_desktop_gif_runtime.py": "--evidence-dir",
    "validate_desktop_group_pins.py": "--evidence-dir",
    "validate_desktop_photo_album_forward.py": "--evidence-dir",
    "validate_desktop_photo_album_forward_batches.py": "--evidence-dir",
    "validate_desktop_photo_album_outbox.py": "--evidence-dir",
    "validate_desktop_photo_album_split.py": "--evidence-dir",
    "validate_desktop_pinned_messages.py": "--evidence",
    "validate_desktop_private_pins.py": "--evidence-dir",
    "validate_desktop_profile_names.py": "--evidence-dir",
    "validate_desktop_recurring_schedule.py": "--evidence-dir",
    "validate_desktop_saved_groups.py": "--evidence-dir",
    "validate_desktop_scheduled_snapshot.py": "--evidence-dir",
    "validate_desktop_template_photo_albums.py": "--evidence-dir",
    "validate_desktop_template_photo_batch.py": "--evidence-dir",
    "validate_desktop_template_video_note.py": "--evidence-dir",
    "validate_desktop_template_voice.py": "--evidence-dir",
    "validate_desktop_text_outbox.py": "--evidence-dir",
    "validate_email_smtp.py": "--evidence-dir",
    "validate_group_pin_notify_sdk.py": "--evidence-dir",
    "validate_media_album_batches.py": "--evidence-dir",
    "validate_media_album_forwards.py": "--evidence-dir",
    "validate_media_album_uploads.py": "--evidence-dir",
    "validate_message_forward_once.py": "--evidence-dir",
    "validate_message_forward_outbox.py": "--evidence-dir",
    "validate_message_media_read_sdk.py": "--evidence-dir",
    "validate_message_pin_scope_sdk.py": "--evidence-dir",
    "validate_message_pins_sdk.py": "--evidence",
    "validate_message_send_idempotency.py": "--evidence-dir",
    "validate_photo_album_forward_comments.py": "--evidence-dir",
    "validate_photo_album_forward_outbox.py": "--evidence-dir",
    "validate_photo_album_outbox.py": "--evidence-dir",
    "validate_profile_names.py": "--evidence-dir",
    "validate_profile_stories.py": "--evidence-dir",
    "validate_quick_reply_late_ack.py": "--evidence-dir",
    "validate_recurring_schedule.py": "--evidence-dir",
    "validate_scheduled_forward.py": "--evidence-dir",
    "validate_scheduled_media_albums.py": "--evidence-dir",
    "validate_scheduled_photo_album_forward.py": "--evidence-dir",
    "validate_scheduled_photo_albums.py": "--evidence-dir",
    "validate_scheduled_photo_splits.py": "--evidence-dir",
    "validate_server_entrypoint.py": "--evidence-dir",
    "validate_session_call_settings_sdk.py": "--evidence-dir",
    "validate_sweep_process_cleanup.py": "--evidence-dir",
    "validate_text_outbox.py": "--evidence-dir",
    "validate_user_avatar.py": "--evidence-dir",
    "validate_user_avatar_sdk.py": "--evidence-dir",
}

REQUIRED_QT = {
    "validate_desktop_phone_sign_in.py",
    "validate_desktop_proxy_runtime.py",
    "validate_desktop_stars_history.py",
    "validate_desktop_join_requests.py",
    "validate_desktop_story_album_sharing.py",
    "validate_desktop_business_link_sharing.py",
    "validate_desktop_invitation_link_sharing.py",
    "validate_desktop_story_archive.py",
    "validate_desktop_story_recent.py",
    "validate_desktop_story_albums.py",
    "validate_desktop_story_management.py",
    "validate_desktop_tls_runtime.py",
    "validate_desktop_pinned_messages.py",
    "validate_windows_native_diagnostics.py",
    "validate_desktop_language_packs.py",
    "validate_archive_windows.py",
    "validate_channel_creation.py",
    "validate_desktop_account_runtime.py",
    "validate_desktop_business_bot_animation.py",
    "validate_desktop_business_bot_bio.py",
    "validate_desktop_business_bot_chats.py",
    "validate_desktop_business_bot_deletion.py",
    "validate_desktop_business_bot_deletion_events.py",
    "validate_desktop_business_bot_edits.py",
    "validate_desktop_business_bot_execution.py",
    "validate_desktop_business_bot_files.py",
    "validate_desktop_business_bot_media.py",
    "validate_desktop_business_bot_media_deletion_events.py",
    "validate_desktop_business_bot_media_read.py",
    "validate_desktop_business_bot_music.py",
    "validate_desktop_business_bot_name.py",
    "validate_desktop_business_bot_photo.py",
    "validate_desktop_business_bot_received_deletion.py",
    "validate_desktop_business_bot_sticker.py",
    "validate_desktop_business_bot_username.py",
    "validate_desktop_business_bot_video.py",
    "validate_desktop_business_bot_video_note.py",
    "validate_desktop_business_bot_voice.py",
    "validate_desktop_cache_storage.py",
    "validate_desktop_call_authorization.py",
    "validate_desktop_contact_selection.py",
    "validate_desktop_contact_stories.py",
    "validate_desktop_contact_updates.py",
    "validate_desktop_conversation_calls.py",
    "validate_desktop_custom_status.py",
    "validate_desktop_download_transfer.py",
    "validate_desktop_folder_badges.py",
    "validate_desktop_gif_runtime.py",
    "validate_desktop_group_pins.py",
    "validate_desktop_photo_album_forward.py",
    "validate_desktop_photo_album_forward_batches.py",
    "validate_desktop_photo_album_outbox.py",
    "validate_desktop_photo_album_split.py",
    "validate_desktop_private_pins.py",
    "validate_desktop_recurring_schedule.py",
    "validate_desktop_saved_groups.py",
    "validate_desktop_scheduled_snapshot.py",
    "validate_desktop_template_video_note.py",
    "validate_desktop_template_voice.py",
    "validate_desktop_text_outbox.py",
    "validate_profile_stories.py",
}

QT_ARGUMENTS = {
    "validate_desktop_phone_sign_in.py",
    "validate_desktop_proxy_runtime.py",
    "validate_desktop_stars_history.py",
    "validate_desktop_join_requests.py",
    "validate_desktop_story_album_sharing.py",
    "validate_desktop_business_link_sharing.py",
    "validate_desktop_invitation_link_sharing.py",
    "validate_desktop_story_archive.py",
    "validate_desktop_story_recent.py",
    "validate_desktop_story_albums.py",
    "validate_desktop_story_management.py",
    "validate_desktop_tls_runtime.py",
    "validate_desktop_pinned_messages.py",
    "validate_windows_native_diagnostics.py",
    "validate_desktop_language_packs.py",
    "validate_archive_windows.py",
    "validate_channel_creation.py",
    "validate_desktop_account_recovery.py",
    "validate_desktop_account_runtime.py",
    "validate_desktop_account_sign_out.py",
    "validate_desktop_business_bot_animation.py",
    "validate_desktop_business_bot_bio.py",
    "validate_desktop_business_bot_chats.py",
    "validate_desktop_business_bot_deletion.py",
    "validate_desktop_business_bot_deletion_events.py",
    "validate_desktop_business_bot_edits.py",
    "validate_desktop_business_bot_execution.py",
    "validate_desktop_business_bot_files.py",
    "validate_desktop_business_bot_media.py",
    "validate_desktop_business_bot_media_deletion_events.py",
    "validate_desktop_business_bot_media_read.py",
    "validate_desktop_business_bot_music.py",
    "validate_desktop_business_bot_name.py",
    "validate_desktop_business_bot_photo.py",
    "validate_desktop_business_bot_received_deletion.py",
    "validate_desktop_business_bot_sticker.py",
    "validate_desktop_business_bot_username.py",
    "validate_desktop_business_bot_video.py",
    "validate_desktop_business_bot_video_note.py",
    "validate_desktop_business_bot_voice.py",
    "validate_desktop_business_bots.py",
    "validate_desktop_cache_storage.py",
    "validate_desktop_call_authorization.py",
    "validate_desktop_call_history.py",
    "validate_desktop_call_messages.py",
    "validate_desktop_cold_session_end.py",
    "validate_desktop_contact_selection.py",
    "validate_desktop_contact_stories.py",
    "validate_desktop_contact_updates.py",
    "validate_desktop_conversation_calls.py",
    "validate_desktop_custom_notification_tones.py",
    "validate_desktop_custom_status.py",
    "validate_desktop_download_transfer.py",
    "validate_desktop_folder_badges.py",
    "validate_desktop_gif_runtime.py",
    "validate_desktop_group_pins.py",
    "validate_desktop_gui_smoke.py",
    "validate_desktop_interface_scale.py",
    "validate_desktop_message_anchor.py",
    "validate_desktop_message_deletion.py",
    "validate_desktop_native_typing.py",
    "validate_desktop_notification_activity.py",
    "validate_desktop_notification_rules.py",
    "validate_desktop_notification_sound.py",
    "validate_desktop_notification_tones.py",
    "validate_desktop_notification_volume.py",
    "validate_desktop_photo_album_forward.py",
    "validate_desktop_photo_album_forward_batches.py",
    "validate_desktop_photo_album_outbox.py",
    "validate_desktop_photo_album_split.py",
    "validate_desktop_prepared_archive.py",
    "validate_desktop_preview_ui.py",
    "validate_desktop_private_pins.py",
    "validate_desktop_profile_names.py",
    "validate_desktop_reaction_settings.py",
    "validate_desktop_favorite_reaction.py",
    "validate_desktop_recurring_schedule.py",
    "validate_desktop_saved_groups.py",
    "validate_desktop_scheduled_snapshot.py",
    "validate_desktop_secondary_sign_in.py",
    "validate_desktop_support_chat.py",
    "validate_desktop_template_photo_albums.py",
    "validate_desktop_template_photo_batch.py",
    "validate_desktop_template_video_note.py",
    "validate_desktop_template_voice.py",
    "validate_desktop_text_outbox.py",
    "validate_desktop_ui_workflows.py",
    "validate_preview_document_media.py",
    "validate_profile_stories.py",
}

COMMAND_TIMEOUTS = {
    # Dedicated real phone UI matrix; native children keep their 90/60-second bounds.
    "validate_desktop_phone_sign_in.py": 1200,
    "validate_phone_sign_in_sdk.py": 300,
    "validate_phone_auth_persistence.py": 300,
    "validate_phone_signup.py": 300,
    # Four owned service/proxy pairs, each with three desktop processes.
    "validate_desktop_proxy_runtime.py": 600,
    # Two durable storage runs; each native child keeps its 120-second limit.
    "validate_desktop_join_requests.py": 300,
    # Portable matrices contain 66/444 storage-cases; SDK children keep their own 120-second limits.
    "validate_message_forward_once.py": 1200,
    "validate_message_forward_outbox.py": 14400,
    # New language workflow owns 90-second native children and actual restart probes.
    "validate_desktop_language_packs.py": 1200,
    # Whole-suite budgets; each native invocation retains its own 120-second limit.
    "validate_desktop_photo_album_forward.py": 1200,
    "validate_desktop_photo_album_split.py": 1200,
    "validate_scheduled_photo_splits.py": 1200,
    "validate_desktop_photo_album_forward_batches.py": 14400,
    "validate_desktop_pinned_messages.py": 1200,

    "validate_desktop_preview_ui.py": 750,
    "validate_desktop_ui_workflows.py": 660,
}

# These validators' default paths require Windows plugins, DLLs or protected storage.
NEEDS_PLATFORM = {
    "validate_sqlite_runtime.py": {"win32"},
    "validate_portable_tls.py": {"linux", "darwin"},
    "validate_desktop_tls_runtime.py": {"linux", "darwin"},
    "validate_archive_windows.py": {"win32"},
    "validate_channel_creation.py": {"win32"},
    "validate_cpp_tls_client.py": {"win32"},
    "validate_desktop_account_recovery.py": {"win32"},
    "validate_desktop_account_runtime.py": {"win32"},
    "validate_desktop_cache_storage.py": {"win32"},
    "validate_desktop_contact_selection.py": {"win32"},
    "validate_desktop_contact_stories.py": {"win32"},
    "validate_desktop_contact_updates.py": {"win32"},
    "validate_desktop_download_transfer.py": {"win32"},
    "validate_desktop_folder_badges.py": {"win32"},
    "validate_desktop_gif_runtime.py": {"win32"},
    "validate_desktop_pinned_messages.py": {"win32"},
    "validate_desktop_recurring_schedule.py": {"win32"},
    "validate_desktop_saved_groups.py": {"win32"},
    "validate_desktop_scheduled_snapshot.py": {"win32"},
    "validate_profile_stories.py": {"win32"},
    "validate_windows_installer.py": {"win32"},
    "validate_windows_native_diagnostics.py": {"win32"},
}


@dataclass(frozen=True)
class ValidationPlan:
    name: str
    command: tuple[str, ...] = ()
    skip: str = ""


def partition_plans(plans: list[ValidationPlan], count: int) -> list[list[ValidationPlan]]:
    """Balance existing command budgets without changing commands, skips or execution order."""
    if count < 1:
        raise ValueError("Shard count must be positive")
    names = [plan.name for plan in plans]
    if len(names) != len(set(names)):
        raise ValueError("Validator names must be unique")
    if count == 1:
        return [plans]
    loads = [0] * count
    assignments: dict[str, int] = {}
    for plan in sorted(plans, key=lambda plan: (-COMMAND_TIMEOUTS.get(plan.name, 200), plan.name)):
        index = min(range(count), key=lambda index: (loads[index], index))
        assignments[plan.name] = index
        # Keep assignment independent of machine-specific missing dependencies.
        loads[index] += COMMAND_TIMEOUTS.get(plan.name, 200)
    return [[plan for plan in plans if assignments[plan.name] == index] for index in range(count)]


def find_built_binary(stem: str, roots: list[Path]) -> Path | None:
    filename = stem + (".exe" if sys.platform == "win32" else "")
    candidates = []
    for root in roots:
        for config in ("Release", "Debug", ""):
            directories = (
                root / config,
                root / "client" / "src" / config,
                root / "client" / "src" / "core" / config,
            )
            for directory in directories:
                candidates.append(directory / filename)
                if sys.platform == "darwin":
                    candidates.append(directory / (stem + ".app") / "Contents" / "MacOS" / stem)
    return max(
        (path for path in candidates if path.is_file()),
        key=lambda path: path.stat().st_mtime_ns,
        default=None,
    )


def plan_validator(
    path: Path,
    args: argparse.Namespace,
    roots: list[Path],
    env: dict[str, str],
    platform: str = sys.platform,
) -> ValidationPlan:
    name = path.name
    if name == "validate_linux_media_runtime.py":
        if platform != "linux":
            return ValidationPlan(name, skip="SKIP_PLATFORM (native Linux required)")
        if not env.get("TELEGRAM_LINUX_MEDIA_PREFIX"):
            return ValidationPlan(name, skip="SKIP_EXTERNAL (private Linux media prefix required)")
    if name in EXTERNAL_ONLY:
        return ValidationPlan(name, skip="SKIP_EXTERNAL")
    platforms = NEEDS_PLATFORM.get(name)
    if platforms and platform not in platforms:
        return ValidationPlan(name, skip=f"SKIP_PLATFORM ({platform} not in {sorted(platforms)})")
    command = [sys.executable, str(path)]
    executables = dict(EXECUTABLE_ARGUMENTS.get(name, {}))
    if name in BINARY_ARGUMENTS:
        executables["--binary"] = BINARY_ARGUMENTS[name]
    for option, stem in executables.items():
        binary = find_built_binary(stem, roots)
        if stem == "core_service_chain_test" and not args.build_dir:
            configured = env.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY")
            if configured:
                binary = (REPO / configured).resolve()
        if not binary or not binary.is_file():
            return ValidationPlan(name, skip=f"SKIP_NO_BINARY ({stem})")
        command.extend((option, str(binary.resolve())))
    optional_stem = OPTIONAL_BINARY_ARGUMENTS.get(name)
    if optional_stem:
        binary = find_built_binary(optional_stem, roots)
        if name == "validate_scheduled_photo_splits.py":
            if binary and args.qt_bin:
                command.extend(("--binary", str(binary.resolve()), "--qt-bin", str(args.qt_bin)))
            else:
                command.append("--api-only")
        elif binary:
            command.extend(("--binary", str(binary.resolve())))
    if name == "validate_business_bot_chats.py":
        sdk = find_built_binary("business_bot_chats_sdk_test", roots)
        if sdk:
            command.extend(("--sdk", str(sdk.resolve())))
    if name == "validate_business_qr_sharing.py":
        core = find_built_binary("attachment_comment_test", roots)
        if core:
            command.extend(("--core-binary", str(core.resolve())))
        desktop = find_built_binary("app_desktop", roots)
        if desktop and args.qt_bin:
            command.extend(("--desktop-binary", str(desktop.resolve()), "--qt-bin", str(args.qt_bin),
                            "--case", "comment", "--storage", "sqlite", "--theme", "light"))
    if name in REQUIRED_QT and args.qt_bin is None:
        return ValidationPlan(name, skip="SKIP_NO_QT (use --qt-bin or TELEGRAM_QT_BIN)")
    if name in QT_ARGUMENTS and args.qt_bin:
        command.extend(("--qt-bin", str(args.qt_bin)))
    if name in SOURCE_REFERENCE:
        if not args.reference_root:
            return ValidationPlan(name, skip="SKIP_NO_REFERENCE (use --reference-root)")
        command.extend(("--reference-root", str(args.reference_root)))
    if name in ASSET_RENDERER_CONSUMERS:
        asset_renderer = getattr(args, "asset_renderer", None)
        asset_renderer_repo = getattr(args, "asset_renderer_repo", None)
        if asset_renderer:
            command.extend(("--renderer", str(asset_renderer)))
        if asset_renderer_repo:
            command.extend(("--renderer-repo", str(asset_renderer_repo)))
    if name == REFERENCE_RENDERER:
        if not args.typing_renderer:
            return ValidationPlan(name, skip="SKIP_REFERENCE_RENDERER (use --typing-renderer)")
        command.extend((
            "--reference-root", str(args.reference_root),
            "--lib-ui-root", str(args.reference_root / "Telegram/lib_ui"),
            "--renderer", str(args.typing_renderer),
            "--verify-only",
        ))
    if name == "validate_attachment_fixture_ready.py":
        command.extend(("--source", str(REPO)))
    source_manifest = getattr(args, "source_manifest", None)
    if name in SOURCE_MANIFEST_CONSUMERS and source_manifest:
        command.extend(("--source-manifest", str(source_manifest)))
    evidence_option = EVIDENCE_ARGUMENTS.get(name)
    if evidence_option:
        command.extend((evidence_option, str(args.evidence_root / path.stem)))
    command.extend(EXTRA_ARGUMENTS.get(name, ()))
    if name == "validate_desktop_ui_workflows.py" and platform == "win32":
        command.extend(("--require-native-audio", "--app-timeout", "360"))
    return ValidationPlan(name, tuple(command))


def _stop_validator(process: subprocess.Popen[str]) -> None:
    """Stop this invocation's tree; Unix validators have their own session."""
    if sys.platform == "win32":
        if process.poll() is None:
            tool = Path(os.environ.get("SystemRoot", "C:/Windows")) / "System32" / "taskkill.exe"
            try:
                result = subprocess.run(
                    [str(tool), "/PID", str(process.pid), "/T", "/F"],
                    capture_output=True, check=False, timeout=5,
                )
                if result.returncode and process.poll() is None:
                    print("[cleanup] Could not confirm owned validator tree termination", file=sys.stderr)
            except (OSError, subprocess.SubprocessError) as error:
                print(f"[cleanup] Owned validator tree termination: {type(error).__name__}", file=sys.stderr)
    else:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        except OSError as error:
            print(f"[cleanup] Owned validator group termination: {type(error).__name__}", file=sys.stderr)
    try:
        if process.poll() is None:
            process.kill()
    except OSError as error:
        print(f"[cleanup] Owned validator termination: {type(error).__name__}", file=sys.stderr)


def _run_validator(
    command: tuple[str, ...], *, env: dict[str, str], timeout: int,
) -> subprocess.CompletedProcess[str]:
    """Retain timeout output and failure status while stopping owned descendants."""
    with subprocess.Popen(
        command, cwd=str(REPO), env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, encoding="utf-8", errors="replace", start_new_session=sys.platform != "win32",
    ) as process:
        try:
            stdout, stderr = process.communicate(timeout=timeout)
        except subprocess.TimeoutExpired as error:
            _stop_validator(process)
            stdout, stderr = process.communicate()
            error.output = stdout
            error.stderr = stderr
            raise
        except BaseException:
            _stop_validator(process)
            raise
        return subprocess.CompletedProcess(command, process.returncode, stdout, stderr)


def run_plans(
    plans: list[ValidationPlan], env: dict[str, str], result_path: Path | None = None,
    *, shard_scope: dict | None = None,
) -> int:
    passed = failed = skipped = 0
    fail_names = []
    results = []

    def record(
        row: dict | None = None, stdout: str | bytes = "", stderr: str | bytes = "",
    ) -> None:
        if row is not None:
            results.append(row)
        if result_path is None:
            return
        log_folder = result_path.parent / (result_path.stem + "-logs")
        if row is not None and "command" in row:
            log_folder.mkdir(parents=True, exist_ok=True)
            for label, content in (("stdout", stdout), ("stderr", stderr)):
                path = log_folder / (Path(row["name"]).stem + "." + label + ".log")
                if isinstance(content, bytes):
                    content = content.decode("utf-8", errors="replace")
                path.write_text(content, encoding="utf-8")
                row[label] = str(path.resolve())
        document = {
            "completed": len(results) == len(plans), "planned": len(plans),
            "passed": passed, "failed": failed, "skipped": skipped, "results": results,
        }
        if shard_scope is not None:
            document["shard"] = shard_scope
        result_path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")

    if result_path is not None:
        result_path.parent.mkdir(parents=True, exist_ok=True)
        record()
    print(f"running {len(plans)} validators (skipping {len(EXTERNAL_ONLY)} external-only)")
    print("-" * 78)
    for plan in plans:
        if plan.skip:
            print(f"[--] {plan.name:46s} {plan.skip}")
            skipped += 1
            record({"name": plan.name, "status": "skipped", "reason": plan.skip})
            continue
        started = time.monotonic()
        try:
            result = _run_validator(plan.command, env=env, timeout=COMMAND_TIMEOUTS.get(plan.name, 200))
        except (OSError, subprocess.SubprocessError) as error:
            print(f"[!!] {plan.name:46s} ERROR  {error}")
            failed += 1
            fail_names.append(plan.name)
            record({"name": plan.name, "status": "failed", "command": list(plan.command),
                    "seconds": time.monotonic() - started, "error": str(error)},
                   getattr(error, "stdout", "") or "", getattr(error, "stderr", "") or "")
            continue
        output = result.stdout.strip().splitlines()
        last = output[-1] if output else ""
        if result.returncode == 0:
            print(f"[OK] {plan.name:46s} {last[:50]}")
            passed += 1
        else:
            print(f"[!!] {plan.name:46s} rc={result.returncode}  {last[:50]}")
            for label, content in (("stdout", result.stdout), ("stderr", result.stderr)):
                if content:
                    print(f"    --- {label} ---")
                    for line in content.rstrip().splitlines():
                        print(f"    {line}")
            failed += 1
            fail_names.append(plan.name)
        record({"name": plan.name, "status": "passed" if result.returncode == 0 else "failed",
                "command": list(plan.command), "returncode": result.returncode,
                "seconds": time.monotonic() - started}, result.stdout, result.stderr)
    print("-" * 78)
    print(f"summary: {passed} passed | {failed} failed | {skipped} skipped")
    if fail_names:
        print("failures:", ", ".join(fail_names))
    return 1 if failed else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, action="append", default=[],
                        help="Search this build directory; can be repeated")
    parser.add_argument("--qt-bin", type=Path,
                        default=os.environ.get("TELEGRAM_QT_BIN") or None)
    parser.add_argument("--reference-root", type=Path)
    parser.add_argument("--typing-renderer", type=Path)
    parser.add_argument("--asset-renderer", type=Path,
                        help="Pinned local renderer for Business source asset checks")
    parser.add_argument("--asset-renderer-repo", type=Path,
                        help="Pinned local renderer source repository for asset checks")
    parser.add_argument("--source-manifest", type=Path,
                        help="Explicit frozen source manifest for consumers that verify its hashes")
    parser.add_argument("--only", action="append", default=[], metavar="VALIDATOR.py",
                        help="Run only this exact validator filename; can be repeated")
    parser.add_argument("--evidence-root", type=Path,
                        help="New directory for this run's per-validator evidence")
    parser.add_argument("--plan-json", type=Path,
                        help="Write commands/skips to this file without running checks")
    parser.add_argument("--result-json", type=Path,
                        help="Write per-check status and complete stdout/stderr logs during execution")
    parser.add_argument("--shard-index", type=int, default=0,
                        help="Zero-based isolated validator partition")
    parser.add_argument("--shard-count", type=int, default=1,
                        help="Combine all numbered results before platform acceptance")
    args = parser.parse_args(argv)
    if args.shard_count < 1 or not 0 <= args.shard_index < args.shard_count:
        parser.error("Require --shard-count >= 1 and 0 <= --shard-index < --shard-count")
    if args.source_manifest:
        args.source_manifest = args.source_manifest.resolve()
        if not args.source_manifest.is_file():
            parser.error(f"--source-manifest is not a file: {args.source_manifest}")
    for directory in args.build_dir:
        if not directory.is_dir():
            parser.error(f"--build-dir is not a directory: {directory}")
    for option in ("qt_bin", "reference_root"):
        directory = getattr(args, option)
        if directory is not None:
            directory = Path(directory).resolve()
            if not directory.is_dir():
                parser.error(f"--{option.replace('_', '-')} is not a directory: {directory}")
            setattr(args, option, directory)
    if args.typing_renderer:
        args.typing_renderer = args.typing_renderer.resolve()
        if not args.typing_renderer.is_file():
            parser.error(f"--typing-renderer is not an executable file: {args.typing_renderer}")
        if not args.reference_root or not (args.reference_root / "Telegram/lib_ui").is_dir():
            parser.error("--typing-renderer requires --reference-root with Telegram/lib_ui")
    roots = (
        [directory.resolve() for directory in args.build_dir] if args.build_dir
        else sorted(path for path in REPO.glob("build*") if path.is_dir())
    )
    scripts = sorted((REPO / "scripts").glob("validate_*.py"))
    unknown = set(args.only) - {path.name for path in scripts}
    if unknown:
        parser.error(f"Unknown validator filenames: {', '.join(sorted(unknown))}")
    if args.only:
        scripts = [path for path in scripts if path.name in args.only]
    args.evidence_root = (
        args.evidence_root or REPO / "artifacts" / "validator-sweep" / uuid.uuid4().hex
    ).resolve()
    if args.evidence_root.exists():
        parser.error(f"Evidence root already exists: {args.evidence_root}")
    if args.result_json:
        args.result_json = args.result_json.resolve()
        if args.result_json.exists():
            parser.error(f"Result file already exists: {args.result_json}")
        log_folder = args.result_json.parent / (args.result_json.stem + "-logs")
        if log_folder.exists():
            parser.error(f"Result log directory already exists: {log_folder}")
    env = os.environ.copy()
    if args.build_dir:
        # Optional SDK checks also consume this variable inside their own
        # parsers; an explicit build selection must not inherit another build.
        env.pop("TELEGRAM_CORE_SERVICE_CHAIN_BINARY", None)
        env.pop("TELEGRAM_NOTIFICATION_TONES_TEST_BINARY", None)
    if args.qt_bin:
        env["TELEGRAM_QT_BIN"] = str(args.qt_bin)
        env["PATH"] = os.pathsep.join((str(args.qt_bin), env.get("PATH", "")))
    # Piped Windows stdio otherwise falls back to the locale codec. Preserve
    # actual check failures even when their output contains Unicode.
    env["PYTHONIOENCODING"] = "utf-8"
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    plans = [plan_validator(path, args, roots, env) for path in scripts]
    shard_scope = None
    if args.shard_count > 1:
        names = [plan.name for plan in plans]
        partitions = partition_plans(plans, args.shard_count)
        plans = partitions[args.shard_index]
        source_head = os.environ.get("GITHUB_SHA")
        if not source_head and args.source_manifest:
            source_head = json.loads(args.source_manifest.read_text(encoding="utf-8")).get("head")
        shard_scope = {
            "schema": "validator-sweep-shard/v1", "index": args.shard_index,
            "count": args.shard_count, "full_names": names,
            "selected_names": [plan.name for plan in plans], "only": args.only,
            "source_head": source_head, "platform": sys.platform,
            "architecture": platform.machine(),
            "sweep_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        }
    if args.plan_json:
        args.plan_json.parent.mkdir(parents=True, exist_ok=True)
        args.plan_json.write_text(json.dumps([
            {"name": plan.name, "command": list(plan.command), "skip": plan.skip}
            for plan in plans
        ], indent=2) + "\n", encoding="utf-8")
        if shard_scope is not None:
            Path(str(args.plan_json) + ".scope.json").write_text(
                json.dumps(shard_scope, indent=2) + "\n", encoding="utf-8")
        print(f"Planned {len(plans)} validators; no checks executed: {args.plan_json}")
        return 0
    if any(EVIDENCE_ARGUMENTS.get(plan.name) for plan in plans if not plan.skip):
        args.evidence_root.mkdir(parents=True, exist_ok=False)
    return run_plans(plans, env, result_path=args.result_json, shard_scope=shard_scope)


if __name__ == "__main__":
    sys.exit(main())
