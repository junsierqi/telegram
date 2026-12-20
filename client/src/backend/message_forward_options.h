#pragma once

namespace telegram_like::client::backend {
struct MessageForwardOptions {
    bool drop_author = false;
    bool drop_media_captions = false;
    bool silent = false;

    [[nodiscard]] bool is_default() const noexcept {
        return !drop_author && !drop_media_captions && !silent;
    }
    [[nodiscard]] bool valid() const noexcept {
        return !drop_media_captions || drop_author;
    }
    bool operator==(const MessageForwardOptions&) const = default;
};
} // namespace telegram_like::client::backend
