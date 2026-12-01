#include "animation/webm_animation.h"
#include "media/sticker_limits.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <algorithm>
#include <array>
#include <future>
#include <iostream>
#include <stdexcept>

using namespace telegram_like::client::animation;
namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "fixture open failed");
    return file.readAll();
}
QByteArray sha(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
void compare(const QImage& frame, const QByteArray& reference, int index) {
    require(frame.size() == QSize(64, 64) && frame.format() == QImage::Format_ARGB32_Premultiplied,
            "Frame geometry/format differs");
    // Independent libvpx/FFmpeg reference, frozen before the production adapter.
    // Alpha is exact. Separate FFmpeg versions may round RGB conversion by 1-2.
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            const auto pixel = frame.pixel(x, y);
            const auto* expected =
                reinterpret_cast<const unsigned char*>(reference.constData()) + (index * 4096 + y * 64 + x) * 4;
            require(qAlpha(pixel) == expected[3], "Independent alpha plane differs");
            require(std::abs(qRed(pixel) - expected[2]) <= 2 && std::abs(qGreen(pixel) - expected[1]) <= 2 &&
                        std::abs(qBlue(pixel) - expected[0]) <= 2,
                    "Independent RGB frame differs");
        }
    }
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 2, "Expected output directory or --expect-unavailable");
        const QDir fixtures(QString::fromUtf8(ANIMATION_TEST_FIXTURES));
        const auto transparent = read(fixtures.filePath("transparent.webm"));
        if (QString::fromUtf8(argv[1]) == "--expect-unavailable") {
            require(!WebmAnimation::runtime_available(), "Isolated runtime unexpectedly available");
            WebmError error{};
            require(!WebmAnimation::open(transparent, &error) && error == WebmError::RuntimeUnavailable,
                    "Missing runtime was not explicit");
            std::cout << "Missing-runtime checks passed\n";
            return 0;
        }
        QDir output(QString::fromUtf8(argv[1]));
        require(output.exists(), "Output directory missing");
        const auto opaque = read(fixtures.filePath("opaque.webm")),
                   reference = read(fixtures.filePath("transparent_reference.bgra"));
        require(sha(transparent) == "01ac69ecd60e878918d55bb7cd06a65d9e023f75d2fb9c798e5dc16cca91861a",
                "Transparent fixture changed");
        require(sha(opaque) == "47b5fc76c6beef8123584066d3be99f986fdfb3b3856ee0e9eba966e37991f30",
                "Opaque fixture changed");
        require(reference.size() == 65536 &&
                    sha(reference) == "1bc6f08c8d8a05ce10a63ea67677a0ed132c197ef3361aadaa7090a9d1457761",
                "Independent reference changed");
        require(WebmAnimation::runtime_available(), "Expected local FFmpeg runtime missing");
        WebmError error{};
        auto animation = WebmAnimation::open(transparent, &error);
        require(animation && error == WebmError::None && animation->information().size == QSize(64, 64),
                "Transparent WebM open failed");
        std::array<QImage, 4> images;
        for (int i = 0; i < 4; ++i) {
            auto frame = animation->next();
            require(bool(frame), "Transparent frame missing");
            require(frame->timestamp_ms == i * 250 && frame->duration_ms == 250, "Frame timing differs");
            compare(frame->image, reference, i);
            images[i] = frame->image;
        }
        require(animation->information().has_alpha && !animation->next() && animation->error() == WebmError::None,
                "Transparent EOF/alpha differs");
        require(images[0] != images[3], "Animation did not move");
        compare(images[0], reference, 0);
        require(images[0].save(output.filePath("transparent-first.png")) &&
                    images[3].save(output.filePath("transparent-last.png")),
                "Capture failed");
        require(animation->rewind(), "Rewind failed");
        auto scaled = animation->next({32, 32});
        require(scaled && scaled->image.size() == QSize(32, 32) && qAlpha(scaled->image.pixel(0, 0)) == 0 &&
                    qAlpha(scaled->image.pixel(10, 10)) == 255,
                "Scaled alpha differs");
        auto solid = WebmAnimation::open(opaque);
        require(bool(solid), "Opaque open failed");
        for (int i = 0; i < 4; ++i) {
            auto frame = solid->next();
            require(bool(frame), "Opaque frame missing");
            for (int y = 0; y < 64; ++y) {
                for (int x = 0; x < 64; ++x) {
                    auto pixel = frame->image.pixel(x, y);
                    require(qAlpha(pixel) == 255 && qRed(pixel) > 240 && qGreen(pixel) < 5 && qBlue(pixel) < 5,
                            "Opaque color differs");
                }
            }
        }
        require(!solid->next() && !solid->information().has_alpha && solid->error() == WebmError::None,
                "Opaque EOF differs");
        require(animation->rewind() && solid->rewind(), "Independent rewind failed");
        require(animation->next()->image == images[0] && qAlpha(solid->next()->image.pixel(0, 0)) == 255 &&
                    animation->next()->image == images[1],
                "Independent cursors leaked");
        require(animation->rewind(), "Concurrent rewind failed");
        std::array<std::future<std::optional<WebmFrame>>, 4> workers;
        for (auto& worker : workers) {
            worker = std::async(std::launch::async, [&] { return animation->next(); });
        }
        std::array<qint64, 4> timestamps{};
        int index = 0;
        for (auto& worker : workers) {
            auto frame = worker.get();
            require(bool(frame), "Concurrent frame missing");
            timestamps[index++] = frame->timestamp_ms;
            compare(frame->image, reference, int(frame->timestamp_ms / 250));
        }
        std::sort(timestamps.begin(), timestamps.end());
        require(timestamps == std::array<qint64, 4>{0, 250, 500, 750}, "Concurrent cursor duplicated");
        QByteArray external = transparent;
        auto borrowed = QByteArray::fromRawData(external.constData(), external.size());
        auto owned = WebmAnimation::open(borrowed);
        require(bool(owned), "Borrowed input open failed");
        external.fill('\0');
        compare(owned->next()->image, reference, 0);
        for (const auto& invalid : {QByteArray{}, QByteArray("invalid"), transparent.left(20),
                                    QByteArray(telegram_like::client::media::maximum_sticker_bytes + 1, 'x')}) {
            require(!WebmAnimation::open(invalid, &error) && error != WebmError::None, "Invalid input accepted");
        }
        auto unsupported = transparent;
        unsupported.replace("V_VP9", "V_AV1");
        require(!WebmAnimation::open(unsupported, &error) && error != WebmError::None, "Unsupported codec accepted");
        for (int length : {int(transparent.size() / 2), int(transparent.size() - 10)}) {
            auto truncated = WebmAnimation::open(transparent.left(length));
            if (truncated) {
                int frames = 0;
                while (truncated->next()) {
                    require(++frames <= 4, "Truncated input did not terminate");
                }
            }
        }
        require(animation->rewind() && !animation->next({100000, 100000}) &&
                    animation->error() == WebmError::ResourceLimit,
                "Output allocation bound missing");
        require(animation->rewind() && animation->next()->image == images[0], "Rewind did not recover after error");
        std::cout << "WebM alpha, independent frames, timing, ownership, concurrency, limits and rewind passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
