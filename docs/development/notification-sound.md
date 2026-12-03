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
the message notification path. Custom tones and reaction/poll notification preferences remain separate
unfinished work. Category/peer volume uses the account-local controls below. Cloud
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

## Category and conversation volume

`NotificationVolumeSettings` keeps category and conversation overrides in local
QSettings under a hashed provider/transport/server endpoint/stable authenticated
user ID. Login email is not part of this identity. Conversations are hashed
inside that namespace. Preview keys and unrelated cache scopes are unchanged.
Missing or malformed overrides inherit; playback resolves peer, category, then
master volume. Overrides replace percentages rather than multiplying them.
The existing master APIs and `play()` remain available; `play(int)` applies an
explicit valid 1..100 volume without modifying the master preference.

Category sliders save and preview on completed mouse/keyboard interaction.
Their initial display defaults to 100 when unset, as in the pinned source,
while incoming playback inherits until the user sets an override. The category
tone chooser has no volume slider. Peer tone dialogs preview a draft; Cancel
and Escape discard it. Save persists local volume before submitting cloud sound
policy, matching `RingtonesBox` ordering. Local write failure blocks the cloud
request and permits retry. If the subsequent cloud request fails, the error
explicitly states that volume was saved on this device. These two stores do not
form one transaction. Closed, covered and stale account controls cannot commit.

`scripts/validate_desktop_notification_volume.py` drives actual category and peer
controls, real incoming messages and SQLite reload, with isolated local settings
and muted output. It covers local/cloud failure and retry, cancel/escape,
account ownership, category/peer precedence and authoritative sound suppression.
The standalone player test covers endpoint/account isolation, invalid local
values and explicit QAudioOutput volume. Physical speakers and global pixel
parity remain separate acceptance.

Custom playback adds a bounded in-memory QIODevice source while retaining the
existing `play()` and `play(int)` interfaces. The player releases the previous
media source before replacing its buffer. Its standalone test decodes successive
custom/default/custom sources with actual muted output and checks source hashes
and explicit volume. Account catalogue/cache details and the bounded native/service
acceptance are documented in `notification-tones.md`.
