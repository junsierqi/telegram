#pragma once

#include <cstddef>
#include <functional>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <utility>

namespace telegram_like::client::transport {

// Keep uncertain mutations identifiable across retries. The owner includes its
// account and canonical operation in the key. Identifiers do not grant access.
class MutationRequestCache final {
public:
    using TokenFactory = std::function<std::string()>;

    explicit MutationRequestCache(std::size_t max_entries = 256,
                                  std::size_t max_pending_bytes = 16 * 1024 * 1024,
                                  TokenFactory tokens = {})
        : max_entries_(max_entries), max_pending_bytes_(max_pending_bytes), tokens_(std::move(tokens)) {
    }

    std::optional<std::string> acquire(const std::string& key) {
        std::lock_guard lock(mutex_);
        if (const auto found = pending_.find(key); found != pending_.end()) {
            return found->second;
        }
        if (key.empty() || pending_.size() >= max_entries_ || key.size() > max_pending_bytes_
            || pending_bytes_ > max_pending_bytes_ - key.size()) {
            return std::nullopt;
        }
        std::string token;
        try {
            token = tokens_ ? tokens_() : make_token();
        } catch (...) {
            return std::nullopt;
        }
        if (token.empty() || token.size() > max_pending_bytes_ - key.size()
            || pending_bytes_ > max_pending_bytes_ - key.size() - token.size()) {
            return std::nullopt;
        }
        pending_.emplace(key, token);
        pending_bytes_ += key.size() + token.size();
        return token;
    }

    void complete(const std::string& key, const std::string& token) {
        std::lock_guard lock(mutex_);
        const auto found = pending_.find(key);
        if (found != pending_.end() && found->second == token) {
            pending_bytes_ -= found->first.size() + found->second.size();
            pending_.erase(found);
        }
    }

    void clear() {
        std::lock_guard lock(mutex_);
        pending_.clear();
        pending_bytes_ = 0;
    }

private:
    static std::string make_token() {
        constexpr auto digits = "0123456789abcdef";
        std::random_device random;
        std::string token;
        token.reserve(32);
        for (int index = 0; index < 16; ++index) {
            const auto value = random() & 255;
            token.push_back(digits[value >> 4]);
            token.push_back(digits[value & 15]);
        }
        return token;
    }

    std::mutex mutex_;
    std::unordered_map<std::string, std::string> pending_;
    std::size_t pending_bytes_ = 0;
    std::size_t max_entries_;
    std::size_t max_pending_bytes_;
    TokenFactory tokens_;
};

} // namespace telegram_like::client::transport
