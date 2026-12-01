#include "animation/webm_animation.h"
#include "animation/frame_geometry.h"
#include "media/document_media.h"
#include "media/sticker_limits.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QLibraryInfo>
#include <QSysInfo>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace telegram_like::client::animation {
namespace {
#define ANIMATION_FFMPEG_FUNCTIONS(F)                                                                                  \
    F(format, avformat_version)                                                                                        \
    F(format, avformat_alloc_context) F(format, avformat_free_context) F(format, av_find_input_format)                 \
        F(format, avformat_open_input) F(format, avformat_close_input) F(format, av_read_frame)                        \
            F(format, avio_alloc_context) F(format, avio_context_free) F(codec, avcodec_version)                       \
                F(codec, avcodec_find_decoder_by_name) F(codec, avcodec_alloc_context3)                                \
                    F(codec, avcodec_parameters_to_context) F(codec, avcodec_open2) F(codec, avcodec_free_context)     \
                        F(codec, avcodec_send_packet) F(codec, avcodec_receive_frame) F(codec, av_packet_alloc)        \
                            F(codec, av_packet_free) F(codec, av_packet_unref) F(codec, av_new_packet)                 \
                                F(codec, av_packet_get_side_data) F(util, avutil_version) F(util, av_malloc)           \
                                    F(util, av_free) F(util, av_freep) F(util, av_frame_alloc) F(util, av_frame_free)  \
                                        F(util, av_frame_unref) F(util, av_pix_fmt_desc_get) F(util, av_rescale_q)     \
                                            F(scale, swscale_version) F(scale, sws_getCachedContext)                   \
                                                F(scale, sws_freeContext) F(scale, sws_scale)                          \
                                                    F(scale, sws_getCoefficients) F(scale, sws_setColorspaceDetails)

bool load_library(QLibrary& library, const QString& base, int major) {
#if defined(Q_OS_WIN)
    const auto file = base + "-" + QString::number(major) + ".dll";
#elif defined(Q_OS_MACOS)
    const auto file = "lib" + base + "." + QString::number(major) + ".dylib";
#elif defined(Q_OS_ANDROID)
    const auto file = "lib" + base + ".so";
#else
    const auto file = "lib" + base + ".so." + QString::number(major);
#endif
    const auto app = QCoreApplication::applicationDirPath();
    const QStringList roots{app, QDir(app).filePath("../Frameworks"), QLibraryInfo::path(QLibraryInfo::BinariesPath),
                            QLibraryInfo::path(QLibraryInfo::LibrariesPath)};
    library.setLoadHints(QLibrary::PreventUnloadHint);
    for (const auto& root : roots) {
        const auto path = QDir(root).filePath(file);
        if (!QFileInfo::exists(path)) {
            continue;
        }
        library.setFileName(path);
        if (library.load()) {
            return true;
        }
    }
    return false;
}
struct Api {
    QLibrary format, codec, util, scale;
    bool available = false;
#define DECLARE_FFMPEG(library, name) decltype(&::name) name = nullptr;
    ANIMATION_FFMPEG_FUNCTIONS(DECLARE_FFMPEG)
#undef DECLARE_FFMPEG
    Api() {
        if (!load_library(util, "avutil", 59) || !load_library(codec, "avcodec", 61) ||
            !load_library(format, "avformat", 61) || !load_library(scale, "swscale", 8)) {
            return;
        }
#define LOAD_FFMPEG(library, name)                                                                                     \
    name = reinterpret_cast<decltype(name)>(library.resolve(#name));                                                   \
    if (!name)                                                                                                         \
        return;
        ANIMATION_FFMPEG_FUNCTIONS(LOAD_FFMPEG)
#undef LOAD_FFMPEG
        available = (avcodec_version() >> 16) == LIBAVCODEC_VERSION_MAJOR &&
                    (avformat_version() >> 16) == LIBAVFORMAT_VERSION_MAJOR &&
                    (avutil_version() >> 16) == LIBAVUTIL_VERSION_MAJOR &&
                    (swscale_version() >> 16) == LIBSWSCALE_VERSION_MAJOR;
    }
};
const Api& api() {
    // Process-lifetime code bindings only. Media/account/playback state is
    // never stored here, and native code remains loaded for outstanding work.
    static const auto* value = new Api;
    return *value;
}
#undef ANIMATION_FFMPEG_FUNCTIONS
constexpr int maximum_packets_per_advance = 4096, maximum_queued_frames = 8;
constexpr qint64 maximum_queued_bytes = 64LL * 1024 * 1024;
} // namespace

struct WebmAnimation::Impl {
    const Api& functions = api();
    QByteArray bytes;
    qint64 cursor = 0;
    mutable std::mutex mutex;
    WebmInformation info;
    WebmError failure = WebmError::None;
    AVFormatContext* format = nullptr;
    AVIOContext* io = nullptr;
    AVCodecContext* color = nullptr;
    AVCodecContext* alpha = nullptr;
    const AVCodec* decoder = nullptr;
    AVCodecParameters* parameters = nullptr;
    AVPacket* packet = nullptr;
    AVPacket* alpha_packet = nullptr;
    AVFrame* color_frame = nullptr;
    AVFrame* alpha_frame = nullptr;
    SwsContext* scaler = nullptr;
    int video = -1;
    AVRational time_base{0, 1};
    bool opened = false, direct_alpha = false, alpha_ready = false, ended = false;
    QByteArray alpha_plane;
    QSize alpha_size;
    std::deque<WebmFrame> ready;
    qint64 queued_bytes = 0, last_absolute = 0, last_relative = 0, last_duration = 0;
    std::optional<qint64> first_absolute;
    int total_frames = 0;

    explicit Impl(const QByteArray& input) : bytes(input.constData(), input.size()) {}
    ~Impl() {
        release();
    }
    void fail(WebmError error) {
        failure = error;
        ready.clear();
        queued_bytes = 0;
    }
    static int read(void* opaque, uint8_t* destination, int requested) {
        auto& self = *static_cast<Impl*>(opaque);
        if (requested <= 0) {
            return AVERROR(EINVAL);
        }
        const auto count = std::min<qint64>(requested, self.bytes.size() - self.cursor);
        if (count <= 0) {
            return AVERROR_EOF;
        }
        std::memcpy(destination, self.bytes.constData() + self.cursor, std::size_t(count));
        self.cursor += count;
        return int(count);
    }
    static int64_t seek(void* opaque, int64_t offset, int whence) {
        auto& self = *static_cast<Impl*>(opaque);
        if (whence & AVSEEK_SIZE) {
            return int64_t(self.bytes.size());
        }
        whence &= ~AVSEEK_FORCE;
        qint64 base = 0;
        if (whence == SEEK_CUR) {
            base = self.cursor;
        } else if (whence == SEEK_END) {
            base = self.bytes.size();
        } else if (whence != SEEK_SET) {
            return AVERROR(EINVAL);
        }
        if (offset < -base || offset > self.bytes.size() - base) {
            return AVERROR(EINVAL);
        }
        self.cursor = base + offset;
        return int64_t(self.cursor);
    }
    void release() {
        if (!functions.available) {
            return;
        }
        ready.clear();
        queued_bytes = 0;
        functions.av_frame_free(&color_frame);
        functions.av_frame_free(&alpha_frame);
        functions.av_packet_free(&packet);
        functions.av_packet_free(&alpha_packet);
        functions.avcodec_free_context(&color);
        functions.avcodec_free_context(&alpha);
        if (scaler) {
            functions.sws_freeContext(scaler);
        }
        scaler = nullptr;
        if (format) {
            if (opened) {
                functions.avformat_close_input(&format);
            } else {
                functions.avformat_free_context(format);
            }
            format = nullptr;
        }
        if (io) {
            functions.av_freep(&io->buffer);
            functions.avio_context_free(&io);
        }
        parameters = nullptr;
        decoder = nullptr;
        opened = false;
    }
    AVCodecContext* make_context() {
        auto* context = functions.avcodec_alloc_context3(decoder);
        if (!context) {
            return nullptr;
        }
        if (functions.avcodec_parameters_to_context(context, parameters) < 0) {
            functions.avcodec_free_context(&context);
            return nullptr;
        }
        context->thread_count = 1;
        context->max_pixels = media::maximum_sticker_pixels;
        context->pkt_timebase = time_base;
        if (functions.avcodec_open2(context, decoder, nullptr) < 0) {
            functions.avcodec_free_context(&context);
            return nullptr;
        }
        return context;
    }
    bool initialize() {
        cursor = 0;
        failure = WebmError::None;
        info = {};
        ended = false;
        direct_alpha = false;
        alpha_ready = false;
        alpha_plane.clear();
        alpha_size = {};
        first_absolute.reset();
        last_absolute = last_relative = last_duration = 0;
        total_frames = 0;
        video = -1;
        if (!functions.available) {
            fail(WebmError::RuntimeUnavailable);
            return false;
        }
        format = functions.avformat_alloc_context();
        if (!format) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        auto* buffer = static_cast<unsigned char*>(functions.av_malloc(32768));
        if (!buffer) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        io = functions.avio_alloc_context(buffer, 32768, 0, this, read, nullptr, seek);
        if (!io) {
            functions.av_free(buffer);
            fail(WebmError::ResourceLimit);
            return false;
        }
        format->pb = io;
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        format->max_streams = 8;
        const auto* input = functions.av_find_input_format("matroska");
        if (!input || functions.avformat_open_input(&format, nullptr, input, nullptr) < 0) {
            fail(WebmError::InvalidInput);
            return false;
        }
        opened = true;
        for (unsigned i = 0; i < format->nb_streams; ++i) {
            if (format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                video = int(i);
                break;
            }
        }
        if (video < 0) {
            fail(WebmError::NotSupported);
            return false;
        }
        const auto* stream = format->streams[video];
        parameters = stream->codecpar;
        time_base = stream->time_base;
        if (!media::valid_sticker_dimensions(parameters->width, parameters->height) || time_base.num <= 0 ||
            time_base.den <= 0) {
            fail(WebmError::InvalidInput);
            return false;
        }
        if (parameters->codec_id != AV_CODEC_ID_VP8 && parameters->codec_id != AV_CODEC_ID_VP9) {
            fail(WebmError::NotSupported);
            return false;
        }
        const bool vp9 = parameters->codec_id == AV_CODEC_ID_VP9;
        decoder = functions.avcodec_find_decoder_by_name(vp9 ? "libvpx-vp9" : "libvpx");
        direct_alpha = decoder != nullptr;
        if (!decoder) {
            decoder = functions.avcodec_find_decoder_by_name(vp9 ? "vp9" : "vp8");
        }
        if (!decoder) {
            fail(WebmError::NotSupported);
            return false;
        }
        color = make_context();
        packet = functions.av_packet_alloc();
        alpha_packet = functions.av_packet_alloc();
        color_frame = functions.av_frame_alloc();
        alpha_frame = functions.av_frame_alloc();
        if (!color || !packet || !alpha_packet || !color_frame || !alpha_frame) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        info.size = {parameters->width, parameters->height};
        if (format->duration != AV_NOPTS_VALUE && format->duration > 0) {
            info.duration_ms = format->duration / 1000;
        }
        return true;
    }
    bool copy_alpha() {
        const auto* description = functions.av_pix_fmt_desc_get(AVPixelFormat(alpha_frame->format));
        if (!description || description->nb_components < 1 || description->comp[0].depth != 8 ||
            description->comp[0].step != 1 || description->comp[0].offset != 0 || description->comp[0].shift != 0 ||
            !media::valid_sticker_dimensions(alpha_frame->width, alpha_frame->height)) {
            fail(WebmError::NotSupported);
            return false;
        }
        const int plane = description->comp[0].plane;
        if (plane < 0 || plane >= AV_NUM_DATA_POINTERS || !alpha_frame->data[plane] ||
            qAbs(qint64(alpha_frame->linesize[plane])) < alpha_frame->width) {
            fail(WebmError::DecodeFailed);
            return false;
        }
        alpha_size = {alpha_frame->width, alpha_frame->height};
        alpha_plane.resize(qsizetype(alpha_size.width()) * alpha_size.height());
        for (int y = 0; y < alpha_size.height(); ++y) {
            std::memcpy(alpha_plane.data() + qsizetype(y) * alpha_size.width(),
                        alpha_frame->data[plane] + qint64(y) * alpha_frame->linesize[plane],
                        std::size_t(alpha_size.width()));
        }
        return true;
    }
    bool decode_alpha(const uint8_t* data, std::size_t count) {
        if (!alpha) {
            alpha = make_context();
        }
        if (!alpha || count == 0 || count > std::size_t(media::maximum_sticker_bytes)) {
            fail(WebmError::DecodeFailed);
            return false;
        }
        functions.av_packet_unref(alpha_packet);
        if (functions.av_new_packet(alpha_packet, int(count)) < 0) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        std::memcpy(alpha_packet->data, data, count);
        alpha_packet->pts = packet->pts;
        alpha_packet->dts = packet->dts;
        alpha_packet->duration = packet->duration;
        alpha_packet->flags = packet->flags;
        if (functions.avcodec_send_packet(alpha, alpha_packet) < 0) {
            fail(WebmError::DecodeFailed);
            return false;
        }
        alpha_ready = false;
        for (int i = 0; i < maximum_queued_frames; ++i) {
            const auto result = functions.avcodec_receive_frame(alpha, alpha_frame);
            if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) {
                return true;
            }
            if (result < 0 || !copy_alpha()) {
                if (failure == WebmError::None) {
                    fail(WebmError::DecodeFailed);
                }
                return false;
            }
            alpha_ready = true;
            functions.av_frame_unref(alpha_frame);
        }
        fail(WebmError::ResourceLimit);
        return false;
    }
    bool enqueue_color(qint64 packet_pts, qint64 packet_duration) {
        if (!media::valid_sticker_dimensions(color_frame->width, color_frame->height)) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        const auto* description = functions.av_pix_fmt_desc_get(AVPixelFormat(color_frame->format));
        if (!description) {
            fail(WebmError::NotSupported);
            return false;
        }
        const bool paired = info.has_alpha && !direct_alpha;
        if (paired && !alpha_ready) {
            return true;
        }
        if (paired &&
            (alpha_size != QSize(color_frame->width, color_frame->height) || description->comp[0].depth != 8)) {
            fail(WebmError::DecodeFailed);
            return false;
        }
        QImage image(color_frame->width, color_frame->height, QImage::Format_ARGB32);
        if (image.isNull()) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        const auto output = QSysInfo::ByteOrder == QSysInfo::LittleEndian ? AV_PIX_FMT_BGRA : AV_PIX_FMT_ARGB;
        scaler = functions.sws_getCachedContext(scaler, color_frame->width, color_frame->height,
                                                AVPixelFormat(color_frame->format), image.width(), image.height(),
                                                output, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!scaler) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        if (!(description->flags & AV_PIX_FMT_FLAG_RGB)) {
            int matrix = SWS_CS_DEFAULT;
            if (color_frame->colorspace == AVCOL_SPC_BT709) {
                matrix = SWS_CS_ITU709;
            } else if (color_frame->colorspace == AVCOL_SPC_BT2020_NCL ||
                       color_frame->colorspace == AVCOL_SPC_BT2020_CL) {
                matrix = SWS_CS_BT2020;
            }
            const auto* coefficients = functions.sws_getCoefficients(matrix);
            functions.sws_setColorspaceDetails(scaler, coefficients, color_frame->color_range == AVCOL_RANGE_JPEG,
                                               coefficients, 1, 0, 1 << 16, 1 << 16);
        }
        const uint8_t* source[4] = {color_frame->data[0], color_frame->data[1], color_frame->data[2],
                                    color_frame->data[3]};
        uint8_t* destination[4] = {image.bits(), nullptr, nullptr, nullptr};
        const int strides[4] = {int(image.bytesPerLine()), 0, 0, 0};
        if (functions.sws_scale(scaler, source, color_frame->linesize, 0, color_frame->height, destination, strides) !=
            image.height()) {
            fail(WebmError::DecodeFailed);
            return false;
        }
        if (paired) {
            for (int y = 0; y < image.height(); ++y) {
                auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
                for (int x = 0; x < image.width(); ++x) {
                    row[x] = (row[x] & 0x00ffffffu) |
                             (std::uint32_t(quint8(alpha_plane.at(qsizetype(y) * image.width() + x))) << 24);
                }
            }
        }
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        qint64 pts = color_frame->best_effort_timestamp;
        if (pts == AV_NOPTS_VALUE) {
            pts = color_frame->pts;
        }
        if (pts == AV_NOPTS_VALUE) {
            pts = packet_pts;
        }
        qint64 absolute = 0;
        if (pts != AV_NOPTS_VALUE) {
            absolute = functions.av_rescale_q(pts, time_base, AVRational{1, 1000});
            if (absolute == std::numeric_limits<qint64>::min()) {
                fail(WebmError::InvalidInput);
                return false;
            }
        } else if (first_absolute) {
            if (last_absolute > std::numeric_limits<qint64>::max() - last_duration) {
                fail(WebmError::InvalidInput);
                return false;
            }
            absolute = last_absolute + last_duration;
        }
        if (!first_absolute) {
            first_absolute = absolute;
        }
        if (absolute < *first_absolute ||
            (*first_absolute < 0 && absolute > std::numeric_limits<qint64>::max() + *first_absolute)) {
            fail(WebmError::InvalidInput);
            return false;
        }
        const auto relative = absolute - *first_absolute;
        if (total_frames && relative < last_relative) {
            fail(WebmError::InvalidInput);
            return false;
        }
        auto duration = color_frame->duration > 0 ? color_frame->duration : packet_duration;
        if (duration > 0) {
            duration = functions.av_rescale_q(duration, time_base, AVRational{1, 1000});
        } else {
            duration = 0;
        }
        if (duration < 0) {
            fail(WebmError::InvalidInput);
            return false;
        }
        if (ready.size() >= maximum_queued_frames || queued_bytes + image.sizeInBytes() > maximum_queued_bytes) {
            fail(WebmError::ResourceLimit);
            return false;
        }
        info.size = image.size();
        info.has_alpha |= (description->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
        queued_bytes += image.sizeInBytes();
        ready.push_back({std::move(image), relative, duration});
        last_absolute = absolute;
        last_relative = relative;
        last_duration = duration;
        ++total_frames;
        return true;
    }
    bool drain_color(qint64 pts, qint64 duration) {
        for (int i = 0; i < maximum_queued_frames; ++i) {
            const auto result = functions.avcodec_receive_frame(color, color_frame);
            if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) {
                return true;
            }
            if (result < 0 || !enqueue_color(pts, duration)) {
                if (failure == WebmError::None) {
                    fail(WebmError::DecodeFailed);
                }
                return false;
            }
            functions.av_frame_unref(color_frame);
        }
        fail(WebmError::ResourceLimit);
        return false;
    }
    bool advance() {
        for (int i = 0; i < maximum_packets_per_advance; ++i) {
            functions.av_packet_unref(packet);
            const auto read_result = functions.av_read_frame(format, packet);
            if (read_result < 0) {
                ended = true;
                if (read_result != AVERROR_EOF) {
                    fail(WebmError::DecodeFailed);
                    return false;
                }
                const auto sent = functions.avcodec_send_packet(color, nullptr);
                if (sent >= 0 && !drain_color(AV_NOPTS_VALUE, 0)) {
                    return false;
                }
                if (!total_frames && ready.empty()) {
                    fail(WebmError::DecodeFailed);
                }
                return !ready.empty();
            }
            if (packet->stream_index != video) {
                continue;
            }
            if (!direct_alpha) {
                std::size_t count = 0;
                const auto* extra =
                    functions.av_packet_get_side_data(packet, AV_PKT_DATA_MATROSKA_BLOCKADDITIONAL, &count);
                std::uint64_t id = 0;
                if (extra && count >= 8) {
                    for (int b = 0; b < 8; ++b) {
                        id = (id << 8) | extra[b];
                    }
                }
                if (extra && count >= 8 && id == 1) {
                    info.has_alpha = true;
                    if (!decode_alpha(extra + 8, count - 8)) {
                        return false;
                    }
                }
            }
            if (functions.avcodec_send_packet(color, packet) < 0) {
                fail(WebmError::DecodeFailed);
                return false;
            }
            if (!drain_color(packet->pts, packet->duration)) {
                return false;
            }
            if (!ready.empty()) {
                return true;
            }
        }
        fail(WebmError::ResourceLimit);
        return false;
    }
};

WebmAnimation::WebmAnimation(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
WebmAnimation::~WebmAnimation() = default;
bool WebmAnimation::runtime_available() {
    return api().available;
}
std::unique_ptr<WebmAnimation> WebmAnimation::open(const QByteArray& data, WebmError* error) {
    if (error) {
        *error = WebmError::InvalidInput;
    }
    if (data.isEmpty() || data.size() > media::maximum_sticker_bytes) {
        return {};
    }
    auto impl = std::make_unique<Impl>(data);
    if (!impl->initialize()) {
        if (error) {
            *error = impl->failure;
        }
        return {};
    }
    if (error) {
        *error = WebmError::None;
    }
    return std::unique_ptr<WebmAnimation>(new WebmAnimation(std::move(impl)));
}
WebmInformation WebmAnimation::information() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->info;
}
WebmError WebmAnimation::error() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->failure;
}
std::optional<WebmFrame> WebmAnimation::next(QSize box) {
    const std::lock_guard lock(impl_->mutex);
    if (impl_->failure != WebmError::None) {
        return {};
    }
    if (impl_->ready.empty() && (impl_->ended || !impl_->advance())) {
        return {};
    }
    auto frame = std::move(impl_->ready.front());
    impl_->ready.pop_front();
    impl_->queued_bytes -= frame.image.sizeInBytes();
    const auto size = fitted_frame_size(frame.image.size(), box);
    if (qint64(size.width()) * size.height() > media::maximum_decoded_document_pixels) {
        impl_->fail(WebmError::ResourceLimit);
        return {};
    }
    if (size != frame.image.size()) {
        frame.image = frame.image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    if (frame.image.isNull()) {
        impl_->fail(WebmError::ResourceLimit);
        return {};
    }
    return frame;
}
bool WebmAnimation::rewind() {
    const std::lock_guard lock(impl_->mutex);
    impl_->release();
    return impl_->initialize();
}
} // namespace telegram_like::client::animation
