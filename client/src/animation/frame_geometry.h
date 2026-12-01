#pragma once
#include <QSize>
#include <algorithm>

namespace telegram_like::client::animation {
// Empty box preserves the original, including odd dimensions. Format-specific
// callers choose their rounding; Lottie uses2, ordinary RGBA frames use1.
[[nodiscard]] inline QSize fitted_frame_size(QSize original, QSize box, int rounding = 1) {
    if (original.isEmpty() || rounding <= 0) {
        return {};
    }
    if (box.isEmpty()) {
        return original;
    }
    const auto fitted = original.scaled(box, Qt::KeepAspectRatio);
    return {std::max(fitted.width() - fitted.width() % rounding, rounding),
            std::max(fitted.height() - fitted.height() % rounding, rounding)};
}
} // namespace telegram_like::client::animation
