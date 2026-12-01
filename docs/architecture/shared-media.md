# Shared media classification

Shared-media membership uses normalized document attributes before MIME type.
The desktop's local fallback uses the same categories as the Python service:

| Document | Category |
| --- | --- |
| Sticker | Excluded from photos/videos, files and audio |
| Explicitly sent as a file | Files, including image/video/audio MIME types |
| Animation or legacy `image/gif` | GIFs |
| Other image/video | Photos and videos |
| Other audio | Existing aggregate audio group |
| Other attachment | Files |

Caption links are queried independently. Fetch authorization still belongs to
the source conversation; classification cannot grant attachment access.

The reference is `MediaFile::sharedMediaTypes()` in
[`data_media_types.cpp` at the pinned source](https://github.com/telegramdesktop/tdesktop/blob/bf4f714036f21c750d535dab199c811b3f9bfdd4/Telegram/SourceFiles/data/data_media_types.cpp#L1161).
The C++ provider additionally rejects animation attributes on MIME types other
than GIF and MP4, matching the Python document validator.

The own API still aggregates legacy audio and lacks separate normalized voice
and round-video attributes. Those distinctions remain development work; this
fix does not certify every native shared-media category.

Real C++/Python tests cover category queries before process shutdown and file
classification after service restart. The desktop sticker workflow also checks
that a sent sticker is absent from shared photos/videos. Input validation tests
check that unsupported animation MIME types fail before transport.
