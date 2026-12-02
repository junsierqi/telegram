# Shared media classification

Shared-media membership uses normalized document attributes before MIME type.
The desktop's local fallback uses the same categories as the Python service:

| Document | Category |
| --- | --- |
| Sticker | Excluded from photos/videos, files and audio |
| Explicitly sent as a file | Files, including image/video/audio MIME types |
| Animation or legacy `image/gif` | GIFs |
| Other image/video | Photos and videos |
| Normalized voice recording | Voice messages and aggregate audio |
| Normalized music | Music and aggregate audio |
| Normalized round video | Voice messages and round video |
| Legacy audio without normalized attributes | Existing aggregate audio group |
| Other attachment | Files |

Caption links are queried independently. Fetch authorization still belongs to
the source conversation; classification cannot grant attachment access.

The reference is `MediaFile::sharedMediaTypes()` in
[`data_media_types.cpp` at the pinned source](https://github.com/telegramdesktop/tdesktop/blob/bf4f714036f21c750d535dab199c811b3f9bfdd4/Telegram/SourceFiles/data/data_media_types.cpp#L1161).
The C++ provider additionally rejects animation attributes on MIME types other
than GIF and MP4, matching the Python document validator.

The own API and Qt-free codec now recognize `voice`, `music` and `video_note`
document kinds. Voice/music accept audio MIME types and no image dimensions;
video notes accept MP4 and square or unknown dimensions. They retain the existing
duration bounds. Explicit types take precedence over legacy filename conventions
in group rights and voice privacy. Legacy audio without attributes remains in
the existing aggregate group. Desktop recording, presentation and media navigation
integration are still being completed; these contracts do not certify all UI.

Real C++/Python tests cover category queries before process shutdown and file
classification after service restart. The desktop sticker workflow also checks
that a sent sticker is absent from shared photos/videos. Input validation tests
check that unsupported animation MIME types fail before transport.

Send permissions follow the same normalized document priority. An explicit file
requires the file right; a sticker or animation requires the own service's GIF
right, which currently covers both stickers and GIFs. The attachment's MIME type
does not add an unrelated photo or video right. Poll photos retain their separate
photo permission checks. Direct-message voice privacy likewise does not treat an
explicit file named `voice-message.wav` as a voice recording.

The corresponding source rule is `DocumentData::requiredSendRight()` in
[`data_document.cpp` at the pinned source](https://github.com/telegramdesktop/tdesktop/blob/bf4f714036f21c750d535dab199c811b3f9bfdd4/Telegram/SourceFiles/data/data_document.cpp#L1165).
Real TCP checks cover allowed/denied typed uploads, forwarding, failed-write
cleanup, scheduled delivery revalidation, voice privacy and SQLite/JSON restart.
Legacy voice and round-video classification still uses the existing filename
convention when attributes are absent. The real C++ service chain additionally
checks normalized upload replies, push delivery, shared-media membership, local
cache reload and file bytes after Python process restart.
