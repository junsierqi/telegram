#pragma once

namespace telegram_like::client::backend {
struct MessageForwardOptions {
    bool drop_author = false;
    bool drop_media_captions = false;
    bool silent = false;
    long long scheduled_at_ms = 0;

    [[nodiscard]] bool is_default() const noexcept {
        return !drop_author && !drop_media_captions && !silent && !scheduled_at_ms;
    }
    [[nodiscard]] bool valid() const noexcept {
        return (!drop_media_captions || drop_author)
            && scheduled_at_ms >= 0 && scheduled_at_ms <= 253402300799999LL;
    }
    bool operator==(const MessageForwardOptions&) const = default;
};
} // namespace telegram_like::client::backend
