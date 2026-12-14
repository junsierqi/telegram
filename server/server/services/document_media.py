"""Validation for the optional document attributes carried by media messages."""

import struct
from typing import Any

from ..protocol import ErrorCode, ServiceError


_STICKER_MIME = {
    "webp": "image/webp",
    "tgs": "application/x-tgsticker",
    "webm": "video/webm",
}

MAX_VIDEO_NOTE_BYTES = 8 * 1024 * 1024


def voice_document_from_wav(content: bytes) -> dict:
    """Validate the uncompressed RIFF format emitted by the existing recorder."""
    invalid = ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid voice recording.")
    if (not isinstance(content, bytes) or len(content) < 44 or content[:4] != b"RIFF"
            or content[8:12] != b"WAVE" or struct.unpack_from("<I", content, 4)[0] + 8 != len(content)):
        raise invalid
    offset = 12
    format_info = None
    data_size = None
    for _ in range(1024):
        if offset == len(content):
            break
        if offset + 8 > len(content):
            raise invalid
        tag = content[offset:offset + 4]
        size = struct.unpack_from("<I", content, offset + 4)[0]
        start, end = offset + 8, offset + 8 + size
        if end > len(content):
            raise invalid
        if tag == b"fmt ":
            if (format_info is not None or size not in (16, 18)
                    or (size == 18 and content[start + 16:end] != b"\0\0")):
                raise invalid
            format_info = struct.unpack_from("<HHIIHH", content, start)
        elif tag == b"data":
            if data_size is not None:
                raise invalid
            data_size = size
        # The current recorder and Python wave writer omit terminal data padding.
        offset = end if end == len(content) else end + (size & 1)
    if offset != len(content) or format_info is None or not data_size:
        raise invalid
    encoding, channels, rate, byte_rate, alignment, bits = format_info
    if (not 1 <= channels <= 8 or not 1000 <= rate <= 384000
            or (encoding == 1 and bits not in (8, 16, 24, 32))
            or (encoding == 3 and bits not in (32, 64)) or encoding not in (1, 3)
            or alignment != channels * (bits // 8) or byte_rate != rate * alignment
            or data_size % alignment):
        raise invalid
    frames = data_size // alignment
    if not frames or frames > rate * 300:
        raise invalid
    duration = (frames * 1000 + rate - 1) // rate
    return {"kind": "voice", "width": 0, "height": 0, "duration_ms": duration}


def video_note_document_from_mp4(content: bytes) -> dict:
    """Read bounded, self-contained H264 recordings; decoding remains a client check."""
    invalid = ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD, "Choose a valid video recording.")
    if not isinstance(content, bytes) or not 32 <= len(content) <= MAX_VIDEO_NOTE_BYTES:
        raise invalid
    try:
        return _VideoNoteMp4(content).document()
    except (ValueError, struct.error, IndexError):
        raise invalid from None


class _VideoNoteMp4:
    """Current recorder's nonfragmented ISO-BMFF metadata and sample boundaries."""

    def __init__(self, content: bytes) -> None:
        self.content = content
        self.box_budget = 4096
        self.nal_budget = 65536

    def boxes(self, start: int, end: int) -> dict[bytes, list[tuple[int, int]]]:
        result = {}
        while start < end:
            self.box_budget -= 1
            if self.box_budget < 0 or end - start < 8:
                raise ValueError
            size, kind = struct.unpack_from(">I4s", self.content, start)
            header = 8
            if size == 1:
                if end - start < 16:
                    raise ValueError
                size = struct.unpack_from(">Q", self.content, start + 8)[0]
                header = 16
            elif size == 0:
                if kind != b"mdat":
                    raise ValueError
                size = end - start
            if size < header or size > end - start or kind in (b"moof", b"mvex"):
                raise ValueError
            result.setdefault(kind, []).append((start + header, start + size))
            start += size
        return result

    @staticmethod
    def one(boxes: dict, kind: bytes) -> tuple[int, int]:
        values = boxes.get(kind, ())
        if len(values) != 1:
            raise ValueError
        return values[0]

    def time(self, box: tuple[int, int], minimum: int) -> tuple[int, int]:
        start, end = box
        version = self.content[start]
        if version not in (0, 1) or end - start < minimum + version * 12:
            raise ValueError
        if self.content[start + 1:start + 4] != b"\0\0\0":
            raise ValueError
        offset = start + (20 if version else 12)
        scale = struct.unpack_from(">I", self.content, offset)[0]
        duration = struct.unpack_from(">Q" if version else ">I", self.content, offset + 4)[0]
        if not scale or not duration or duration > scale * 61:
            raise ValueError
        return scale, duration

    def table(self, box: tuple[int, int], columns: int, wide: bool = False) -> list[tuple]:
        start, end = box
        if end - start < 8 or self.content[start:start + 4] != b"\0\0\0\0":
            raise ValueError
        count = struct.unpack_from(">I", self.content, start + 4)[0]
        stride = columns * (8 if wide else 4)
        if not 1 <= count <= 20000 or end - start != 8 + count * stride:
            raise ValueError
        form = ">" + ("Q" if wide else "I") * columns
        return [struct.unpack_from(form, self.content, start + 8 + index * stride)
                for index in range(count)]

    def sample_ranges(self, tables: dict, media: list) -> tuple[list, list]:
        start, end = self.one(tables, b"stsz")
        if end - start < 12 or self.content[start:start + 4] != b"\0\0\0\0":
            raise ValueError
        size, count = struct.unpack_from(">II", self.content, start + 4)
        if not 1 <= count <= 20000 or end - start != 12 + (0 if size else count * 4):
            raise ValueError
        sizes = ([size] * count if size else
                 list(struct.unpack_from(">" + "I" * count, self.content, start + 12)))
        if any(not 0 < value <= len(self.content) for value in sizes):
            raise ValueError
        timing = self.table(self.one(tables, b"stts"), 2)
        if (any(not samples or not delta for samples, delta in timing)
                or sum(samples for samples, _ in timing) != count):
            raise ValueError
        wide = b"co64" in tables
        if wide and b"stco" in tables:
            raise ValueError
        offsets = self.table(self.one(tables, b"co64" if wide else b"stco"), 1, wide)
        chunks = self.table(self.one(tables, b"stsc"), 3)
        if (chunks[0][0] != 1 or chunks[-1][0] > len(offsets)
                or any(not samples or description != 1 for _, samples, description in chunks)
                or any(left[0] >= right[0] for left, right in zip(chunks, chunks[1:]))):
            raise ValueError
        ranges = []
        sample = segment = 0
        for index, (offset,) in enumerate(offsets, 1):
            while segment + 1 < len(chunks) and chunks[segment + 1][0] <= index:
                segment += 1
            amount = chunks[segment][1]
            if amount > count - sample:
                raise ValueError
            end = offset + sum(sizes[sample:sample + amount])
            if not any(start <= offset < end <= limit for start, limit in media):
                raise ValueError
            for size in sizes[sample:sample + amount]:
                ranges.append((offset, offset + size))
                offset += size
            sample += amount
        if sample != count:
            raise ValueError
        return ranges, timing

    def video_timing(self, tables: dict, track: dict, timing: list, scale: int,
                     declared: int, movie_scale: int, track_duration: int) -> int:
        deltas = [delta for count, delta in timing for _ in range(count)]
        duration = sum(deltas)
        if not 0 < duration <= scale * 60:
            raise ValueError
        offsets = [0] * len(deltas)
        if b"ctts" in tables:
            composition = self.table(self.one(tables, b"ctts"), 2)
            if (any(not count or offset > scale * 2 for count, offset in composition)
                    or sum(count for count, _ in composition) != len(deltas)):
                raise ValueError
            offsets = [offset for count, offset in composition for _ in range(count)]
        presentation = []
        decode_time = 0
        for delta, offset in zip(deltas, offsets):
            presentation.append((decode_time + offset, decode_time + offset + delta))
            decode_time += delta
        presentation.sort()
        if (not duration <= declared <= presentation[-1][1]
                or any(left[1] != right[0] for left, right in zip(presentation, presentation[1:]))):
            raise ValueError
        if b"edts" in track:
            edits = self.boxes(*self.one(track, b"edts"))
            entries = self.table(self.one(edits, b"elst"), 3)
            if (len(entries) != 1 or entries[0] != (track_duration, presentation[0][0], 65536)):
                raise ValueError
        elif presentation[0][0]:
            raise ValueError
        if abs(track_duration * scale - duration * movie_scale) > max(scale, movie_scale):
            raise ValueError
        return (duration * 1000 + scale - 1) // scale

    def avc_configuration(self, box: tuple[int, int]) -> int:
        start, end = box
        data = self.content[start:end]
        if len(data) < 7 or data[0] != 1 or data[4] & 0xfc != 0xfc:
            raise ValueError
        length_bytes = (data[4] & 3) + 1
        if length_bytes == 3 or data[5] & 0xe0 != 0xe0:
            raise ValueError
        position = 6

        def parameter_sets(count: int, kind: int) -> None:
            nonlocal position
            for _ in range(count):
                if position + 2 > len(data):
                    raise ValueError
                size = struct.unpack_from(">H", data, position)[0]
                position += 2
                if not size or position + size > len(data) or data[position] & 31 != kind:
                    raise ValueError
                position += size

        count = data[5] & 31
        if not count:
            raise ValueError
        parameter_sets(count, 7)
        if position >= len(data) or not data[position]:
            raise ValueError
        count = data[position]
        position += 1
        parameter_sets(count, 8)
        if position < len(data):
            if (data[1] not in (44, 83, 86, 100, 110, 118, 122, 128, 134, 135, 138, 139, 144, 244)
                    or len(data) - position < 4 or data[position] & 0xfc != 0xfc
                    or data[position + 1] & 0xf8 != 0xf8 or data[position + 2] & 0xf8 != 0xf8):
                raise ValueError
            count = data[position + 3]
            position += 4
            parameter_sets(count, 13)
        if position != len(data):
            raise ValueError
        return length_bytes

    def video_samples(self, ranges: list, length_bytes: int) -> None:
        for start, end in ranges:
            has_picture = False
            while start < end:
                self.nal_budget -= 1
                if self.nal_budget < 0 or end - start < length_bytes:
                    raise ValueError
                size = int.from_bytes(self.content[start:start + length_bytes], "big")
                start += length_bytes
                if not size or size > end - start or self.content[start] & 0x80:
                    raise ValueError
                kind = self.content[start] & 31
                if kind not in (1, 5, 6, 7, 8, 9, 12):
                    raise ValueError
                has_picture = has_picture or kind in (1, 5)
                start += size
            if not has_picture:
                raise ValueError

    def audio_configuration(self, box: tuple[int, int], channels: int, rate: int) -> None:
        start, end = box
        data = self.content[start:end]
        if len(data) < 12 or data[:4] != b"\0\0\0\0":
            raise ValueError

        def descriptor(position: int, limit: int, kind: int) -> tuple[int, int]:
            if position >= limit or data[position] != kind:
                raise ValueError
            position += 1
            size = 0
            for _ in range(4):
                if position >= limit:
                    raise ValueError
                value = data[position]
                position += 1
                size = (size << 7) | (value & 127)
                if not value & 128:
                    if size > limit - position:
                        raise ValueError
                    return position, position + size
            raise ValueError

        elementary, elementary_end = descriptor(4, len(data), 3)
        if elementary_end - elementary < 3 or data[elementary + 2] != 0:
            raise ValueError
        decoder, decoder_end = descriptor(elementary + 3, elementary_end, 4)
        if (decoder_end - decoder < 13 or data[decoder] != 0x40
                or data[decoder + 1] >> 2 != 5):
            raise ValueError
        specific, specific_end = descriptor(decoder + 13, decoder_end, 5)
        if specific_end - specific < 2 or data[specific] >> 3 != 2:
            raise ValueError
        frequency = ((data[specific] & 7) << 1) | (data[specific + 1] >> 7)
        configuration = (data[specific + 1] >> 3) & 15
        frequencies = (96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
                       16000, 12000, 11025, 8000, 7350)
        channel_counts = (0, 1, 2, 3, 4, 5, 6, 8)
        if (frequency >= len(frequencies) or frequencies[frequency] != rate
                or not 1 <= configuration < len(channel_counts)
                or channel_counts[configuration] != channels):
            raise ValueError

    def track(self, box: tuple[int, int], movie_scale: int, media: list) -> tuple[dict, list, int, int]:
        children = self.boxes(*box)
        start, end = self.one(children, b"tkhd")
        version = self.content[start]
        if version not in (0, 1) or end - start != 84 + version * 12:
            raise ValueError
        if not self.content[start + 3] & 1:
            raise ValueError
        identifier = struct.unpack_from(">I", self.content, start + (20 if version else 12))[0]
        track_duration = struct.unpack_from(">Q" if version else ">I",
            self.content, start + (28 if version else 20))[0]
        if not identifier or not 0 < track_duration <= movie_scale * 61:
            raise ValueError
        width, height = struct.unpack_from(">II", self.content, end - 8)
        matrix = struct.unpack_from(">9I", self.content, end - 44)
        if matrix != (65536, 0, 0, 0, 65536, 0, 0, 0, 1073741824):
            raise ValueError
        metadata = self.boxes(*self.one(children, b"mdia"))
        scale, duration = self.time(self.one(metadata, b"mdhd"), 24)
        handler, handler_end = self.one(metadata, b"hdlr")
        if handler_end - handler < 24 or self.content[handler:handler + 4] != b"\0\0\0\0":
            raise ValueError
        kind = self.content[handler + 8:handler + 12]
        if kind not in (b"vide", b"soun"):
            raise ValueError
        information = self.boxes(*self.one(metadata, b"minf"))
        references = self.boxes(*self.one(information, b"dinf"))
        reference, reference_end = self.one(references, b"dref")
        if (reference_end - reference < 8
                or self.content[reference:reference + 8] != b"\0\0\0\0\0\0\0\1"):
            raise ValueError
        url = self.one(self.boxes(reference + 8, reference_end), b"url ")
        if self.content[url[0]:url[1]] != b"\0\0\0\1":
            raise ValueError
        tables = self.boxes(*self.one(information, b"stbl"))
        description, description_end = self.one(tables, b"stsd")
        if self.content[description:description + 8] != b"\0\0\0\0\0\0\0\1":
            raise ValueError
        entries = self.boxes(description + 8, description_end)
        if len(entries) != 1:
            raise ValueError
        entry = self.one(entries, b"avc1" if kind == b"vide" else b"mp4a")
        offset, limit = entry
        if limit - offset < (78 if kind == b"vide" else 28):
            raise ValueError
        if self.content[offset:offset + 8] != b"\0\0\0\0\0\0\0\1":
            raise ValueError
        ranges, timing = self.sample_ranges(tables, media)
        if kind == b"soun":
            if width or height or self.content[offset + 8:offset + 10] != b"\0\0":
                raise ValueError
            channels = struct.unpack_from(">H", self.content, offset + 16)[0]
            rate = struct.unpack_from(">I", self.content, offset + 24)[0]
            if (not 1 <= channels <= 8 or rate & 65535 or rate >> 16 != scale
                    or sum(count * delta for count, delta in timing) != duration):
                raise ValueError
            configuration = self.one(self.boxes(offset + 28, limit), b"esds")
            self.audio_configuration(configuration, channels, scale)
            return {}, ranges, identifier, track_duration
        dimensions = struct.unpack_from(">HH", self.content, offset + 24)
        if (not 0 < dimensions[0] <= 1024 or dimensions[0] != dimensions[1]
                or (width, height) != tuple(value << 16 for value in dimensions)):
            raise ValueError
        duration_ms = self.video_timing(tables, children, timing, scale, duration,
            movie_scale, track_duration)
        length_bytes = self.avc_configuration(self.one(self.boxes(offset + 78, limit), b"avcC"))
        self.video_samples(ranges, length_bytes)
        return {"kind": "video_note", "width": dimensions[0], "height": dimensions[1],
                "duration_ms": duration_ms}, ranges, identifier, track_duration

    def document(self) -> dict:
        if self.content[4:8] != b"ftyp":
            raise ValueError
        top = self.boxes(0, len(self.content))
        start, end = self.one(top, b"ftyp")
        brands = [self.content[start:start + 4]]
        brands.extend(self.content[index:index + 4] for index in range(start + 8, end, 4))
        if (end - start < 8 or (end - start) % 4
                or not set(brands) & {b"isom", b"iso2", b"mp41", b"mp42", b"avc1"}):
            raise ValueError
        media = top.get(b"mdat", ())
        if not 1 <= len(media) <= 16 or any(start == end for start, end in media):
            raise ValueError
        movie = self.boxes(*self.one(top, b"moov"))
        scale, movie_duration = self.time(self.one(movie, b"mvhd"), 100)
        tracks = movie.get(b"trak", ())
        if not 1 <= len(tracks) <= 2:
            raise ValueError
        documents, samples, identifiers, durations = [], [], set(), []
        for track in tracks:
            document, ranges, identifier, duration = self.track(track, scale, media)
            if identifier in identifiers:
                raise ValueError
            identifiers.add(identifier)
            durations.append(duration)
            samples.extend(ranges)
            if document:
                documents.append(document)
        samples.sort()
        if (len(documents) != 1 or abs(movie_duration - max(durations)) > 1
                or any(left[1] > right[0] for left, right in zip(samples, samples[1:]))):
            raise ValueError
        # The movie includes any audio tail; video sample/edit timing was checked above.
        duration_ms = (movie_duration * 1000 + scale - 1) // scale
        if not 0 < duration_ms <= 60000:
            raise ValueError
        documents[0]["duration_ms"] = duration_ms
        return documents[0]


def validate_document_media(value: Any, mime_type: str) -> dict:
    if not isinstance(value, dict) or value.keys() - {
        "kind", "width", "height", "duration_ms", "sticker"
    }:
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)

    kind = value.get("kind")
    width = value.get("width", 0)
    height = value.get("height", 0)
    duration = value.get("duration_ms", 0)
    if (kind not in ("regular", "animation", "sticker", "file", "voice", "music", "video_note")
            or any(type(number) is not int or number < 0 for number in (width, height, duration))
            or bool(width) != bool(height)
            or width * height > 64 * 1024 * 1024
            or duration > 9_007_199_254_740_991):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)

    result = {"kind": kind, "width": width, "height": height, "duration_ms": duration}
    if kind == "sticker":
        if not width or width * height > 2560 * 2560:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        result["sticker"] = _validate_sticker(value.get("sticker"), mime_type)
    elif "sticker" in value or (kind == "animation" and mime_type not in ("image/gif", "video/mp4")):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    if kind in ("voice", "music") and (not mime_type.startswith("audio/") or width):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    if kind == "video_note" and (mime_type != "video/mp4" or width != height):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    return result


def _validate_sticker(value: Any, mime_type: str) -> dict:
    if not isinstance(value, dict) or value.keys() - {
        "format", "set_kind", "alt", "set_id", "premium", "text_color"
    }:
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    sticker_format = value.get("format")
    set_kind = value.get("set_kind")
    alt = value.get("alt", "")
    set_id = value.get("set_id", "")
    premium = value.get("premium", False)
    text_color = value.get("text_color", False)
    if (not isinstance(sticker_format, str) or _STICKER_MIME.get(sticker_format) != mime_type
            or set_kind not in ("regular", "masks", "custom_emoji")
            or not _valid_utf8(alt, 4096) or not _valid_utf8(set_id, 512)
            or type(premium) is not bool or type(text_color) is not bool
            or (text_color and set_kind != "custom_emoji")):
        raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
    return {"format": sticker_format, "set_kind": set_kind, "alt": alt, "set_id": set_id,
            "premium": premium, "text_color": text_color}


def _valid_utf8(value: Any, byte_limit: int) -> bool:
    if not isinstance(value, str) or "\x00" in value:
        return False
    try:
        return len(value.encode("utf-8")) <= byte_limit
    except UnicodeEncodeError:
        return False
