#pragma once
#include <QByteArray>
#include <QImage>
#include <QSize>
#include <memory>
#include <optional>

namespace telegram_like::client::animation {
enum class WebmError { None, RuntimeUnavailable, InvalidInput, NotSupported, DecodeFailed, ResourceLimit };
struct WebmInformation {
    QSize size;
    qint64 duration_ms = 0; // 0 means unknown.
    bool has_alpha = false;
};
struct WebmFrame {
    QImage image;
    qint64 timestamp_ms = 0, duration_ms = 0; // Relative to first frame; duration0 may be unknown.
};

// One playback cursor per instance. Input and returned premultiplied images
// are owned; native access is serialized. No filename/URL/provider/view API.
class WebmAnimation final {
public:
    static bool runtime_available();
    static std::unique_ptr<WebmAnimation> open(const QByteArray&, WebmError* error = nullptr);
    ~WebmAnimation();
    WebmAnimation(const WebmAnimation&) = delete;
    WebmAnimation& operator=(const WebmAnimation&) = delete;
    [[nodiscard]] WebmInformation information() const;
    [[nodiscard]] WebmError error() const;
    [[nodiscard]] std::optional<WebmFrame> next(QSize box = {});
    bool rewind();

private:
    struct Impl;
    explicit WebmAnimation(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::animation
