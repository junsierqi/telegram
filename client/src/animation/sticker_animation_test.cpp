#include "animation/sticker_animation.h"
#include <QCoreApplication>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>
#include <stdexcept>
using namespace telegram_like::client::animation;
namespace media = telegram_like::client::media;
namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Fixture missing");
    return file.readAll();
}
QByteArray sha(const QImage& image) {
    return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()),
                                    QCryptographicHash::Sha256)
        .toHex();
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 2, "Expected output directory");
        QDir output(QString::fromUtf8(argv[1]));
        require(output.exists(), "Output directory missing");
        const QDir fixture(QString::fromUtf8(ANIMATION_TEST_FIXTURES));
        const auto webp = read(fixture.filePath("square.webp")), tgs = read(fixture.filePath("moving_square.tgs")),
                   webm = read(fixture.filePath("transparent.webm"));
        require(QCryptographicHash::hash(webp, QCryptographicHash::Sha256).toHex() ==
                    "15206531593938baa1fa42ece754b81d9cfcbf1ce44862aecf4ae14b086c78e1",
                "WebP fixture changed");
        for (auto format : {media::StickerFormat::Webp, media::StickerFormat::Tgs, media::StickerFormat::Webm}) {
            const auto& bytes = format == media::StickerFormat::Webp  ? webp
                                : format == media::StickerFormat::Tgs ? tgs
                                                                      : webm;
            StickerError error{};
            auto cursor = StickerAnimation::open(bytes, format, &error);
            require(cursor && error == StickerError::None, "Cursor open failed");
            const auto info = cursor->information();
            require(info.size == QSize(64, 64) && info.animated == (format != media::StickerFormat::Webp),
                    "Cursor metadata differs");
            auto first = cursor->next();
            require(first && first->timestamp_ms == 0 && qAlpha(first->image.pixel(0, 0)) == 0 &&
                        qAlpha(first->image.pixel(10, 10)) == 255,
                    "First transparency differs");
            const QImage owned = first->image;
            int count = 1;
            qint64 duration = first->duration_ms, last = 0;
            QImage later = owned;
            while (auto frame = cursor->next()) {
                require(++count <= 30 && frame->timestamp_ms > last, "Non-progressing cursor");
                last = frame->timestamp_ms;
                duration += frame->duration_ms;
                later = frame->image;
            }
            const int expected = format == media::StickerFormat::Webp  ? 1
                                 : format == media::StickerFormat::Tgs ? 30
                                                                       : 4;
            require(count == expected && cursor->error() == StickerError::None && !cursor->next(),
                    "Frame count/EOF differs");
            if (info.animated) {
                require(duration == 1000 && later != owned, "Duration/motion differs");
            }
            if (format == media::StickerFormat::Tgs) {
                require(sha(owned) == "d25bc0e1db7ef0c4ef74331a1b33093d4b4401a56892b9801897eba223222b2e",
                        "Independent TGS golden differs");
            }
            if (format == media::StickerFormat::Webp) {
                require(owned.pixelColor(10, 10) == QColor(230, 40, 80), "Independent lossless WebP color differs");
            }
            require(cursor->rewind() && cursor->next()->image == owned, "Rewind/owned output differs");
            require(cursor->rewind(), "Scaling rewind failed");
            auto fitted = cursor->next({32, 32});
            require(fitted && fitted->image.size() == QSize(32, 32) && qAlpha(fitted->image.pixel(0, 0)) == 0,
                    "Scaled transparency differs");
            require(cursor->rewind() && !cursor->next({100000, 100000}) &&
                        cursor->error() == StickerError::ResourceLimit,
                    "Output limit missing");
            require(cursor->rewind() && cursor->next()->image == owned, "Error recovery differs");
            require(owned.save(output.filePath(QString::number(int(format)) + "-first.png")), "Capture failed");
        }
        for (auto format : {media::StickerFormat::Webp, media::StickerFormat::Tgs, media::StickerFormat::Webm}) {
            StickerError error{};
            require(!StickerAnimation::open({}, format, &error) && error != StickerError::None, "Empty data accepted");
            require(!StickerAnimation::open(QByteArray("broken"), format, &error) && error != StickerError::None,
                    "Malformed data accepted");
            require(!StickerAnimation::open(QByteArray(2 * 1024 * 1024 + 1, 'x'), format, &error), "Oversize accepted");
        }
        StickerError error{};
        require(!StickerAnimation::open(webp, static_cast<media::StickerFormat>(99), &error) &&
                    error == StickerError::NotSupported,
                "Unknown format accepted");
        require(!StickerAnimation::open(webm, media::StickerFormat::Webp), "Mismatched image bytes accepted");
        QByteArray png;
        QBuffer pngOutput(&png);
        pngOutput.open(QIODevice::WriteOnly);
        QImage independent(8, 8, QImage::Format_ARGB32);
        independent.fill(Qt::red);
        require(independent.save(&pngOutput, "PNG") && !StickerAnimation::open(png, media::StickerFormat::Webp),
                "Wrong image format was autodetected as WebP");
        auto large = QJsonDocument::fromJson(read(fixture.filePath("moving_square.json"))).object();
        large["w"] = 4096;
        large["h"] = 4096;
        auto vector =
            StickerAnimation::open(QJsonDocument(large).toJson(QJsonDocument::Compact), media::StickerFormat::Tgs);
        require(vector && vector->information().size == QSize(4096, 4096) &&
                    vector->next({224, 224})->image.size() == QSize(224, 224),
                "Source Lottie canvas exemption lost");
        std::cout << "[ok] shared sticker cursor real WebP/TGS/WebM "
                     "alpha/motion/timing/golden/EOF/rewind/limits/errors/owned frames\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
