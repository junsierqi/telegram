#include "animation/lottie_animation.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtZlib/zlib.h>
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
QByteArray sha(const QImage& image) {
    return sha(QByteArray(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()));
}
QByteArray encoded(const QJsonObject& root) {
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}
QByteArray gzip(const QByteArray& bytes) {
    z_stream stream{};
    require(deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK,
            "gzip setup failed");
    QByteArray result(qsizetype(compressBound(uLong(bytes.size()))) + 32, Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.constData()));
    stream.avail_in = uInt(bytes.size());
    stream.next_out = reinterpret_cast<Bytef*>(result.data());
    stream.avail_out = uInt(result.size());
    const auto status = deflate(&stream, Z_FINISH);
    const auto size = stream.total_out;
    deflateEnd(&stream);
    require(status == Z_STREAM_END, "gzip generation failed");
    result.resize(qsizetype(size));
    return result;
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 2, "Expected an isolated output directory");
        QDir output(QString::fromUtf8(argv[1]));
        require(output.exists(), "Output directory missing");
        const QDir fixture(QString::fromUtf8(ANIMATION_TEST_FIXTURES));
        const auto json = read(fixture.filePath("moving_square.json")),
                   tgs = read(fixture.filePath("moving_square.tgs"));
        require(sha(json) == "539c5b8cedc49df7fdb3a439b75c27543cea5632355ce6447759f488a74f20b5",
                "JSON fixture changed");
        require(sha(tgs) == "24fbe98708ec8fb1fac1db2084936e2b6ab70c5681e5d97ef704a0de17b2ccd6", "TGS fixture changed");
        Error error = Error::NotSupported;
        auto animation = LottieAnimation::decode(tgs, {}, &error);
        require(animation && error == Error::None, "Actual TGS decode failed");
        require(animation->information() == Information{QSize(64, 64), 30, 30}, "Source information differs");
        auto plain = LottieAnimation::decode(json);
        require(bool(plain), "Plain JSON decode failed");
        const auto first = animation->frame(0), later = animation->frame(15);
        // Frozen from the independent pinned native C ABI before this adapter,
        // not computed from the adapter under test. Expected bytes are BGRA.
        constexpr auto first_hash = "d25bc0e1db7ef0c4ef74331a1b33093d4b4401a56892b9801897eba223222b2e";
        constexpr auto later_hash = "01d6af2ae2663a553dfa44444b4959e5c076bcf6828447496b99506cd619090f";
        require(sha(first) == first_hash && sha(later) == later_hash, "Independent native frame golden differs");
        require(first != later && first == plain->frame(0) && later == plain->frame(15),
                "Moving/plain-gzip frame mismatch");
        require(first.format() == QImage::Format_ARGB32_Premultiplied && qAlpha(first.pixel(0, 0)) == 0 &&
                    first.pixelColor(10, 10) == QColor(Qt::red),
                "Transparent premultiplied BGRA differs");
        require(first.save(output.filePath("frame0.png")) && later.save(output.filePath("frame15.png")),
                "Frame capture failed");

        auto root = QJsonDocument::fromJson(json).object();
        auto sixty = root;
        sixty["fr"] = 60;
        auto normal = LottieAnimation::decode(encoded(sixty)),
             high = LottieAnimation::decode(encoded(sixty), Options{Quality::High});
        require(normal && high && normal->information().frame_rate == 30 && normal->information().frame_count == 15 &&
                    high->information().frame_rate == 60 && high->information().frame_count == 30,
                "Source default60fps multiplier differs");
        require(normal->frame(7) == high->frame(14), "Default60fps source frame index differs");
        sixty["op"] = 31;
        normal = LottieAnimation::decode(encoded(sixty));
        require(normal && normal->information().frame_count == 16, "Odd source frame count did not ceil");
        auto sync = LottieAnimation::decode(encoded(sixty), Options{Quality::Synchronous});
        require(sync && sync->information().frame_count == 31 && sync->information().frame_rate == 60,
                "Synchronous quality altered native frames");
        sixty["op"] = 420;
        normal = LottieAnimation::decode(encoded(sixty));
        require(normal && normal->information().frame_count == 210, "Source effective210 frame boundary rejected");
        require(!LottieAnimation::decode(encoded(sixty), Options{Quality::High}),
                "Native high-quality frame limit skipped");
        sixty["op"] = 421;
        require(!LottieAnimation::decode(encoded(sixty)), "Default effective frame limit skipped");
        for (const auto& field : QList<QPair<QString, int>>{
                 {"fr", 0}, {"fr", 61}, {"op", 0}, {"op", 211}, {"w", 4097}, {"h", 4097}, {"w", 0}}) {
            auto invalid = root;
            invalid[field.first] = field.second;
            require(!LottieAnimation::decode(encoded(invalid)), "Source metadata bound skipped");
        }
        auto edge = root;
        edge["w"] = 4096;
        edge["h"] = 4096;
        require(bool(LottieAnimation::decode(encoded(edge))), "Source4096 metadata boundary rejected");
        require(animation->frame(-1).isNull() && animation->frame(30).isNull(), "Invalid frame index accepted");
        require(animation->frame(0, FrameRequest{QSize(1000000, 1000000)}).isNull(), "Output pixel budget skipped");
        require(animation->frame_size(QSize(65, 33)) == QSize(32, 32) &&
                    animation->frame_size(QSize(1, 1)) == QSize(2, 2),
                "Source fitted even/min2 size differs");
        auto odd = root;
        odd["w"] = 65;
        odd["h"] = 33;
        auto original = LottieAnimation::decode(encoded(odd));
        require(original && original->frame_size() == QSize(65, 33), "Natural size incorrectly rounded");

        auto wide = root;
        wide["h"] = 32;
        auto layers = wide["layers"].toArray();
        auto layer = layers[0].toObject();
        layer["sw"] = 64;
        layer["sh"] = 32;
        auto transform = layer["ks"].toObject();
        transform["p"] = QJsonObject{{"a", 0}, {"k", QJsonArray{0, 0, 0}}};
        layer["ks"] = transform;
        layers[0] = layer;
        wide["layers"] = layers;
        auto centered = LottieAnimation::decode(encoded(wide));
        require(bool(centered), "Wide fixture failed");
        const auto fitted = centered->frame(0, FrameRequest{QSize(50, 50)});
        require(fitted.size() == QSize(50, 24) && qAlpha(fitted.pixel(0, 12)) == 0 &&
                    qAlpha(fitted.pixel(49, 12)) == 0 && qAlpha(fitted.pixel(1, 12)) == 255 &&
                    qAlpha(fitted.pixel(48, 12)) == 255,
                "Source aspect-centered margins differ");
        require(fitted.save(output.filePath("fitted.png")), "Fit capture failed");
        const auto mirrored = animation->frame(0, FrameRequest{QSize(64, 64), true});
        require(qAlpha(mirrored.pixel(10, 10)) == 0 && mirrored.pixelColor(50, 10) == QColor(Qt::red),
                "Horizontal mirror differs");
        const auto tinted = animation->frame(0, FrameRequest{QSize(64, 64), false, QColor(Qt::green)});
        require(tinted.pixelColor(10, 10) == QColor(Qt::green) && qAlpha(tinted.pixel(0, 0)) == 0,
                "Tint lost alpha/channel order");
        const auto mixed = animation->frame(0, FrameRequest{QSize(64, 64), false, QColor(0, 0, 255, 128)});
        require(mixed.pixel(10, 10) == qRgba(127, 0, 128, 255) && mixed.pixel(0, 0) == 0,
                "Source partial tint changed coverage or RGB blend rounding");
        require(animation->frame(0, FrameRequest{{}, true, QColor(Qt::green)}) == first,
                "Empty source request transformed original frame");
        Options blue;
        blue.colors = {{0xffff0000, 0xff0000ff}};
        auto replaced = LottieAnimation::decode(json, blue);
        require(replaced && replaced->frame(0).pixelColor(10, 10) == QColor(Qt::blue) && animation->frame(0) == first,
                "Color replacement leaked across instances");
        auto skin = root;
        skin["fitz"] = QJsonArray{QJsonObject{{"o", 0xff0000},
                                              {"f12", 0x00ff00},
                                              {"f3", 0x0000ff},
                                              {"f4", 0xff00ff},
                                              {"f5", 0xffff00},
                                              {"f6", 0x00ffff}}};
        const QColor tones[] = {Qt::green, Qt::blue, Qt::magenta, Qt::yellow, Qt::cyan};
        for (int i = 1; i <= 5; ++i) {
            Options options;
            options.skin = SkinModifier(i);
            auto tone = LottieAnimation::decode(encoded(skin), options);
            require(tone && tone->frame(0).pixelColor(10, 10) == tones[i - 1], "Fitz modifier mapping differs");
        }

        auto broken = tgs;
        broken[broken.size() - 8] = char(broken.at(broken.size() - 8) ^ 1);
        require(!LottieAnimation::decode(broken), "Bad gzip CRC accepted");
        require(!LottieAnimation::decode(tgs.chopped(1)) && !LottieAnimation::decode(tgs + 'x'),
                "Truncated/trailing gzip accepted");
        require(!LottieAnimation::decode("not JSON", {}, &error) && error == Error::ParseFailed,
                "Malformed JSON accepted");
        require(!LottieAnimation::decode(QByteArray(2 * 1024 * 1024 + 1, ' ')), "Oversize plain input accepted");
        require(!LottieAnimation::decode(gzip(QByteArray(2 * 1024 * 1024 + 1, ' '))), "Gzip expansion budget skipped");
        require(bool(LottieAnimation::decode(QByteArray::fromHex("efbbbf") + json)) &&
                    bool(LottieAnimation::decode(QByteArray::fromHex("fffe0000") + json)),
                "Source BOM byte skip differs");
        Options invalid;
        invalid.skin = SkinModifier(99);
        require(!LottieAnimation::decode(json, invalid), "Invalid skin enum accepted");
        invalid = {};
        invalid.quality = Quality(99);
        require(!LottieAnimation::decode(json, invalid), "Invalid quality enum accepted");
        auto a = std::async(std::launch::async, [&] { return sha(animation->frame(0)); }),
             b = std::async(std::launch::async, [&] { return sha(animation->frame(15)); });
        require(a.get() == first_hash && b.get() == later_hash, "Serialized concurrent renderer output differs");
        std::cout << "[ok] pinned shared Lottie/TGS native goldens/source "
                     "quality-size-bounds/BGRA-alpha/fit/mirror-tint/colors-Fitz/gzip-CRC-BOM/instance-concurrency; "
                     "decoder fixture only, UI/service/device pending; Qt="
                  << qVersion() << '\n';
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << '\n';
        return 1;
    }
}
