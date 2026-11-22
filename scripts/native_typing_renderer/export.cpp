// Original function bodies are extracted from the pinned source by the
// companion script. This adapter only supplies API/clock/style dependencies.
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <functional>
#include <memory>
#include <set>

using float64 = double;
#define Expects(value) assert(value)
#define Assert(value) assert(value)
#define Ensures(value) assert(value)
namespace crl { using time = qint64; inline time now() { return 10000; } }
namespace Api { enum class SendProgressType { Typing }; }
namespace style { using color = QColor; }
namespace anim {
inline bool disabled = false;
inline bool Disabled() { return disabled; }
using transition = std::function<double(const double&, const double&)>;
#include "typing_ease.inc"
}
#include "typing_styles.inc"
class SendActionAnimation { public: class Impl; };
#include "typing_original.inc"

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc != 2) return 2;
    std::set<int> times;
    for (int time = 0; time < 800; time += 20) times.insert(time);
    for (int time : {-1, 1, 149, 150, 151, 319, 320, 321, 639, 640, 641, 799, 800, 801, 1599, 1600}) times.insert(time);
    QJsonArray cases;
    TypingAnimation animation;
    for (bool disabled : {false, true}) {
        anim::disabled = disabled;
        const auto frames = disabled ? std::set<int>{0, 475, 6000} : times;
        for (int elapsed : frames) for (double dpr : {1., 1.25, 1.5, 1.75, 2., 3.})
            for (const auto* ink : {"#168acd", "#6ab3f3", "#ffffff"}) {
                QImage image(qRound(26*dpr), qRound(20*dpr), QImage::Format_ARGB32_Premultiplied);
                image.setDevicePixelRatio(dpr);
                image.fill(Qt::transparent);
                { QPainter painter(&image); animation.paint(painter, QColor(ink), 1, 14, 26, crl::now()+elapsed); }
                const auto bytes = QByteArrayView(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes());
                const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
                cases.push_back(QJsonObject{{"elapsed", elapsed}, {"disabled", disabled}, {"dpr", dpr}, {"ink", ink}, {"sha256", QString::fromLatin1(hash)}});
            }
    }
    QJsonArray dialogColors,headerColors;
    for(const auto& row:kTypingSourceColors) { QJsonArray colors; for(const auto* color:row) colors.push_back(color); dialogColors.push_back(colors); }
    for(const auto* color:kTypingSourceHeaderColors) headerColors.push_back(color);
    const QJsonObject output{{"schema", "native-typing-reference/v1"}, {"qt_compile", QT_VERSION_STR}, {"qt_runtime", qVersion()},
        {"fingerprint", kTypingSourceFingerprint}, {"width", animation.width()}, {"cases", cases},
        {"dialog_colors",dialogColors},{"header_colors",headerColors}};
    QFile file(QString::fromLocal8Bit(argv[1]));
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(output).toJson()) < 0) return 3;
    return 0;
}
