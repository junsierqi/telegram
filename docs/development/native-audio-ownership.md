# Windows cached-video audio ownership

The Windows cached-video registry establishes a public `QMediaDevices` audio
output notification connection on the application thread before starting its
first audio-enabled decoder worker. The provider belongs to `QApplication`.
Decoding, playback commands and existing worker draining remain asynchronous.
GIF/no-audio workers and other platforms retain their existing paths.

This is lazy initialization at first audio playback. Connecting the Qt signal
initializes the Windows backend; its notification-client constructor enumerates
endpoints synchronously. Driver-dependent initialization latency remains subject
to the original native workflow deadlines. This change does not promise that
hardware enumeration is nonblocking or resolve every historical driver stall.

`validate_desktop_photo_album_forward_batches.py` preserves original process
exits, timeouts, Qt versions, recipient bytes, durable receipts and media checks.
The initial Windows regular-video process, which opens the real source decoder,
also requires both final application phases on the same application owner thread
with an explicit apartment. A restore process that performs no audio playback
does not need to initialize an audio provider. Missing, duplicated,
malformed, unavailable and implicit-MTA end phases fail. The portable
`validate_native_audio_owner_contract.py` checks those rules using phase-string
fixtures; it does not initialize Qt or reproduce a crash.

The retained `5fbb5c8` Windows failure maps through matching DLL/PDB/source hashes
to the audio-device destructor's notification callback removal. An isolated
worker fixture observes the audio provider losing its QObject thread after its
creator QThread is destroyed. Its application-provider control retains ownership;
both isolated runs exit normally. These are lifetime observations, not proof of
the hosted constructor thread, unreadable-address module or a causal repair.

TASK-461 current normal builds, real integration, affected native frames, final
regressions and new full hosted Windows results remain acceptance requirements.
Earlier failures and TASK-460 hosted evidence are retained separately. The whole
desktop and Python service stages, remaining Story pages, system integration and
installation delivery remain open; mobile and Wallet retain their later order.
