# Notification master volume

Desktop notification master volume is a device-local `notifications/volume`
integer from 1 to 100. Missing, malformed or out-of-range stored values use 100.
Qt-free `client_core` and the Python service do not store this device preference.
Python continues to own account/category/peer notification rules.

`NotificationSoundPlayer` uses the pinned desktop default MP3 with QtMultimedia
and a volume-controlled `QAudioOutput`. Builds without Multimedia do not offer
the real master slider or claim adjustable audio. Playback failures are logged;
they do not fall back to a system beep with unrelated volume.

The actual Settings page saves and previews after a completed mouse or keyboard
interaction. Programmatic changes only update the label. Closed or covered
account dialogs cannot commit. Sound-off hides the master control. Existing
silent-message, account, category, peer, read and foreground checks remain in
the message notification path. Category/peer volume overrides, custom tones and
reaction/poll notification preferences remain separate unfinished work. Cloud
category and peer Default / No sound selection is described in
`notification-rules.md`; these controls no longer store project-service policy
in preview/local keys.

Validation uses the standalone `app_desktop_notification_sound_test` for actual
MP3 decoding with muted audio output, plus
`scripts/validate_desktop_notification_sound.py` for a real Qt/SDK/TCP/SQLite
workflow with owned users, local volume persistence, six incoming-policy cases
and affected light/dark captures. The test process uses explicitly muted output;
physical speaker audibility and whole-page pixel parity require separate
acceptance. Neither is inferred from a playback request or decoder completion.

Reference: Telegram Desktop 7.4.4, pinned commit
`bf4f714036f21c750d535dab199c811b3f9bfdd4`,
`settings/sections/settings_notifications.cpp`,
`data/notify/data_peer_notify_volume.cpp`,
`media/audio/media_audio_track.cpp` and `window/notifications_manager.cpp`.
Resource provenance and SHA256 are beside the desktop MP3.
