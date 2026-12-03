# Typed media in the isolated preview provider

The desktop voice recorder uses the provider-neutral typed document-media API.
Providers that omit it return an unsupported error; ordinary attachment uploads
are not a substitute because they cannot retain voice/video/sticker semantics.
The original committed PreviewBackend omitted this capability, causing the full
preview's WAV send assertion to fail before its Settings checks.

The preview implementation reuses its in-memory upload path and portable media
validation. The ACK, synchronized message and forwarded message must retain the
attributes. MIME, dimensions, duration and sticker bounds are checked before
delegating to the upload path. Untyped uploads retain absent metadata.

Run `scripts/validate_preview_document_media.py --binary <app_desktop.exe>
--qt-bin <Qt/bin> --expected-qt-version 6.11.3 --evidence-dir <owned-directory>`.
It invokes the explicit `--ui-preview-document-media-smoke` entry with isolated
settings and owned in-memory conversations. Persistent C++ checks cover typed
ACK/sync/forward, empty captions, fetched bytes, chunked progress, invalid inputs
and legacy untyped uploads. Source/binary hashes and failure output are retained.

This is a fixture provider contract, with no network or microphone requirement.
It establishes neither Python persistence nor official-provider compatibility.
The full preview and real desktop/service integration remain separate checks.
