// Standalone public FFmpeg API probe; no Qt or client_core dependency.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/frame.h>
#include <libavutil/dict.h>
}

#include <dlfcn.h>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

class Library {
public:
    explicit Library(const std::string &path) : handle_(dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
        if (!handle_) {
            throw std::runtime_error(dlerror());
        }
    }

    ~Library() {
        dlclose(handle_);
    }

    Library(const Library &) = delete;
    Library &operator=(const Library &) = delete;

    template <typename Function>
    Function symbol(const char *name) const {
        auto result = reinterpret_cast<Function>(dlsym(handle_, name));
        if (!result) {
            throw std::runtime_error(std::string("Missing public API: ") + name);
        }
        return result;
    }

private:
    void *handle_;
};

#define API(library, name) const auto name = library.symbol<decltype(&::name)>(#name)

void inventory(const Library &codec, const Library &format) {
    API(codec, av_codec_iterate);
    API(codec, av_codec_is_encoder);
    API(codec, av_codec_is_decoder);
    API(codec, avcodec_get_hw_config);
    API(format, av_demuxer_iterate);
    API(format, av_muxer_iterate);
    API(format, avio_enum_protocols);
    void *iterator = nullptr;
    while (const auto *entry = av_codec_iterate(&iterator)) {
        if (av_codec_is_encoder(entry)) {
            std::cout << "encoder\t" << entry->name << '\n';
        }
        if (av_codec_is_decoder(entry)) {
            std::cout << "decoder\t" << entry->name << '\n';
        }
        for (int index = 0; const auto *hardware = avcodec_get_hw_config(entry, index); ++index) {
            std::cout << "hardware\t" << entry->name << ':' << hardware->device_type
                      << ':' << hardware->pix_fmt << ':' << hardware->methods << '\n';
        }
    }
    iterator = nullptr;
    while (const auto *entry = av_demuxer_iterate(&iterator)) {
        std::cout << "demuxer\t" << entry->name << '\n';
    }
    iterator = nullptr;
    while (const auto *entry = av_muxer_iterate(&iterator)) {
        std::cout << "muxer\t" << entry->name << '\n';
    }
    for (int output = 0; output < 2; ++output) {
        iterator = nullptr;
        while (const auto *entry = avio_enum_protocols(&iterator, output)) {
            std::cout << (output ? "output_protocol\t" : "input_protocol\t") << entry << '\n';
        }
    }
}

void encode_and_decode(const Library &codec, const Library &util) {
    API(codec, avcodec_find_encoder_by_name);
    API(codec, avcodec_find_decoder_by_name);
    API(codec, avcodec_alloc_context3);
    API(codec, avcodec_free_context);
    API(codec, avcodec_open2);
    API(codec, avcodec_send_frame);
    API(codec, avcodec_receive_packet);
    API(codec, avcodec_send_packet);
    API(codec, avcodec_receive_frame);
    API(codec, av_packet_alloc);
    API(codec, av_packet_free);
    API(codec, av_packet_unref);
    API(util, av_frame_alloc);
    API(util, av_frame_free);
    API(util, av_frame_get_buffer);
    API(util, av_frame_make_writable);
    const auto *encoder_type = avcodec_find_encoder_by_name("libopenh264");
    const auto *decoder_type = avcodec_find_decoder_by_name("h264");
    if (!encoder_type || !decoder_type) {
        throw std::runtime_error("CPU H264 encoder/decoder unavailable");
    }
    const auto free_context = [&](AVCodecContext *context) { avcodec_free_context(&context); };
    const auto free_frame = [&](AVFrame *frame) { av_frame_free(&frame); };
    const auto free_packet = [&](AVPacket *packet) { av_packet_free(&packet); };
    std::unique_ptr<AVCodecContext, decltype(free_context)> encoder(
        avcodec_alloc_context3(encoder_type), free_context);
    std::unique_ptr<AVCodecContext, decltype(free_context)> decoder(
        avcodec_alloc_context3(decoder_type), free_context);
    std::unique_ptr<AVFrame, decltype(free_frame)> frame(av_frame_alloc(), free_frame);
    std::unique_ptr<AVFrame, decltype(free_frame)> decoded(av_frame_alloc(), free_frame);
    std::unique_ptr<AVPacket, decltype(free_packet)> packet(av_packet_alloc(), free_packet);
    if (!encoder || !decoder || !frame || !decoded || !packet) {
        throw std::runtime_error("Media allocation failed");
    }
    encoder->width = 320;
    encoder->height = 320;
    encoder->pix_fmt = AV_PIX_FMT_YUV420P;
    encoder->time_base = AVRational{1, 20};
    encoder->framerate = AVRational{20, 1};
    encoder->bit_rate = 400000;
    encoder->gop_size = 20;
    encoder->thread_count = 1;
    decoder->thread_count = 1;
    if (avcodec_open2(encoder.get(), encoder_type, nullptr) < 0
        || avcodec_open2(decoder.get(), decoder_type, nullptr) < 0) {
        throw std::runtime_error("CPU H264 context open failed");
    }
    frame->width = encoder->width;
    frame->height = encoder->height;
    frame->format = encoder->pix_fmt;
    if (av_frame_get_buffer(frame.get(), 32) < 0) {
        throw std::runtime_error("CPU frame allocation failed");
    }
    int decoded_frames = 0;
    int encoded_packets = 0;
    const auto receive_frames = [&] {
        while (avcodec_receive_frame(decoder.get(), decoded.get()) >= 0) {
            if (decoded->width != 320 || decoded->height != 320) {
                throw std::runtime_error("Decoded frame dimensions differ");
            }
            ++decoded_frames;
        }
    };
    const auto receive_packets = [&] {
        while (avcodec_receive_packet(encoder.get(), packet.get()) >= 0) {
            ++encoded_packets;
            if (avcodec_send_packet(decoder.get(), packet.get()) < 0) {
                throw std::runtime_error("CPU H264 decode submission failed");
            }
            receive_frames();
            av_packet_unref(packet.get());
        }
    };
    for (int index = 0; index < 20; ++index) {
        if (av_frame_make_writable(frame.get()) < 0) {
            throw std::runtime_error("CPU frame is not writable");
        }
        for (int plane = 0; plane < 3; ++plane) {
            const int size = plane ? 160 : 320;
            for (int row = 0; row < size; ++row) {
                std::memset(frame->data[plane] + row * frame->linesize[plane],
                    plane ? 128 : 32 + index * 8, size);
            }
        }
        frame->pts = index;
        if (avcodec_send_frame(encoder.get(), frame.get()) < 0) {
            throw std::runtime_error("CPU H264 encode submission failed");
        }
        receive_packets();
    }
    if (avcodec_send_frame(encoder.get(), nullptr) < 0) {
        throw std::runtime_error("CPU H264 encoder flush failed");
    }
    receive_packets();
    if (avcodec_send_packet(decoder.get(), nullptr) < 0) {
        throw std::runtime_error("CPU H264 decoder flush failed");
    }
    receive_frames();
    if (encoded_packets != 20 || decoded_frames != 20) {
        throw std::runtime_error("CPU H264 round trip did not return20 frames");
    }
    std::cout << "round_trip_frames\t" << decoded_frames << '\n';
}

void read_https(const Library &format, const Library &util, const char *url, const char *ca_file) {
    API(format, avio_open2);
    API(format, avio_read);
    API(format, avio_closep);
    API(util, av_dict_set);
    API(util, av_dict_free);
    AVDictionary *options = nullptr;
    AVIOContext *input = nullptr;
    av_dict_set(&options, "tls_verify", "1", 0);
    av_dict_set(&options, "ca_file", ca_file, 0);
    av_dict_set(&options, "rw_timeout", "5000000", 0);
    const int status = avio_open2(&input, url, AVIO_FLAG_READ, nullptr, &options);
    av_dict_free(&options);
    if (status < 0) {
        throw std::runtime_error("HTTPS input rejected");
    }
    unsigned char header[12] = {};
    const int size = avio_read(input, header, sizeof(header));
    avio_closep(&input);
    if (size != 12 || std::memcmp(header, "RIFF", 4) || std::memcmp(header + 8, "WAVE", 4)) {
        throw std::runtime_error("HTTPS synthetic PCM payload differs");
    }
    std::cout << "https_payload\twave\n";
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 3 && argc != 5) {
            throw std::runtime_error("Usage: probe LIB_DIRECTORY inventory|codec|https [URL CA_FILE]");
        }
        const std::string directory = argv[1];
        Library util(directory + "/libavutil.so.59");
        Library codec(directory + "/libavcodec.so.61");
        Library format(directory + "/libavformat.so.61");
        API(util, avutil_version);
        API(codec, avcodec_version);
        API(format, avformat_version);
        if ((avutil_version() >> 16) != 59 || (avcodec_version() >> 16) != 61
            || (avformat_version() >> 16) != 61) {
            throw std::runtime_error("Public FFmpeg ABI differs from pinned headers");
        }
        if (std::string(argv[2]) == "inventory") {
            inventory(codec, format);
        } else if (std::string(argv[2]) == "codec") {
            encode_and_decode(codec, util);
        } else if (std::string(argv[2]) == "https" && argc == 5) {
            read_https(format, util, argv[3], argv[4]);
        } else {
            throw std::runtime_error("Unknown probe operation");
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
