#pragma once

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace telegram_like::client::backend {

class PushSubscriptions;

class PushSubscription {
public:
    PushSubscription() = default;
    PushSubscription(const PushSubscription&) = delete;
    PushSubscription& operator=(const PushSubscription&) = delete;
    PushSubscription(PushSubscription&&) noexcept = default;
    PushSubscription& operator=(PushSubscription&& other) noexcept {
        if (this != &other) {
            reset();
            slot_ = std::move(other.slot_);
        }
        return *this;
    }
    ~PushSubscription() { reset(); }

    void reset() noexcept {
        if (slot_) {
            slot_->active->store(false);
            slot_.reset();
        }
    }
    [[nodiscard]] explicit operator bool() const noexcept { return slot_ && slot_->active->load(); }

private:
    friend class PushSubscriptions;
    struct Slot {
        std::shared_ptr<std::atomic<bool>> active = std::make_shared<std::atomic<bool>>(true);
        std::function<void(const std::string&, const std::string&)> handler;
    };
    explicit PushSubscription(std::shared_ptr<Slot> slot) : slot_(std::move(slot)) {}
    std::shared_ptr<Slot> slot_;
};

class PushSubscriptions {
public:
    using Handler = std::function<void(const std::string&, const std::string&)>;
    PushSubscriptions() = default;
    PushSubscriptions(const PushSubscriptions&) = delete;
    PushSubscriptions& operator=(const PushSubscriptions&) = delete;
    ~PushSubscriptions() { clear(); }

    [[nodiscard]] PushSubscription subscribe(Handler handler) {
        if (!handler) {
            return {};
        }
        auto slot = std::make_shared<PushSubscription::Slot>();
        slot->handler = std::move(handler);
        {
            std::lock_guard lock(mutex_);
            std::erase_if(slots_, [](const auto& item) { return item.slot.expired(); });
            slots_.push_back({slot, slot->active});
        }
        return PushSubscription(std::move(slot));
    }

    // Nonblocking cancellation: a callback admitted before reset/clear may finish.
    void clear() {
        std::vector<Entry> entries;
        {
            std::lock_guard lock(mutex_);
            entries.swap(slots_);
        }
        for (const auto& entry : entries) {
            if (const auto active = entry.active.lock()) {
                active->store(false);
            }
        }
    }

    void dispatch(const std::string& type, const std::string& envelope) {
        std::vector<std::shared_ptr<PushSubscription::Slot>> snapshot;
        {
            std::lock_guard lock(mutex_);
            snapshot.reserve(slots_.size());
            for (const auto& entry : slots_) {
                if (auto slot = entry.slot.lock()) {
                    snapshot.push_back(std::move(slot));
                }
            }
        }
        for (const auto& slot : snapshot) {
            if (!slot->active->load()) {
                continue;
            }
            try {
                slot->handler(type, envelope);
            } catch (...) {
                // An independent view must not stop another listener or the dispatcher.
            }
        }
    }

private:
    struct Entry {
        std::weak_ptr<PushSubscription::Slot> slot;
        std::weak_ptr<std::atomic<bool>> active;
    };
    std::mutex mutex_;
    std::vector<Entry> slots_;
};

} // namespace telegram_like::client::backend
