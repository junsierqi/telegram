#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QSize>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace telegram_like::client::animation {

enum class Quality { Default, High, Synchronous };
enum class SkinModifier : std::uint32_t { None, Type12, Type3, Type4, Type5, Type6 };
enum class Error { None, ParseFailed, NotSupported };
struct Options {
    Quality quality = Quality::Default;
    SkinModifier skin = SkinModifier::None;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> colors;
};
struct Information {
    QSize size;
    int frame_rate = 0, frame_count = 0;
    bool operator==(const Information&) const = default;
};
struct FrameRequest {
    // Empty means the original size, without request transformations.
    QSize box;
    bool mirror_horizontal = false;
    QColor colored{0, 0, 0, 0};
};

// Shared Qt image logic, independent of Widgets/Quick, providers and account
// state. Each instance owns a native renderer; rendering is serialized. Owners
// supply scheduling, visibility and asynchronous-result lifetime guards.
class LottieAnimation final {
public:
    static std::unique_ptr<LottieAnimation> decode(const QByteArray&, const Options& options = {},
                                                   Error* error = nullptr);
    ~LottieAnimation();
    LottieAnimation(const LottieAnimation&) = delete;
    LottieAnimation& operator=(const LottieAnimation&) = delete;
    [[nodiscard]] Information information() const;
    [[nodiscard]] QSize frame_size(QSize box = {}) const;
    [[nodiscard]] QImage frame(int index, const FrameRequest& request = {});

private:
    struct Impl;
    explicit LottieAnimation(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::animation
