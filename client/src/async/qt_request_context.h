#pragma once

#include <QMetaObject>
#include <QObject>
#include <QThread>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace telegram_like::client::async {

// Optional Qt adapter utility, never a dependency of the portable core.
// Construct/advance/invalidate on the receiver thread. Invalidate at the start
// of the receiver's destructor, before destroying any state callbacks access.
// Workers capture tokens and call static post; they must not dereference owner.
class QtRequestContext {
    struct State {
        std::mutex mutex;
        QObject* receiver;
        std::uint64_t epoch = 1;
        std::atomic<unsigned> pending {0};
        explicit State(QObject* value) : receiver(value) {}
    };
    std::shared_ptr<State> state_;
public:
    struct Token {
    private:
        friend class QtRequestContext;
        std::shared_ptr<State> state;
        std::uint64_t epoch;
        Token(std::shared_ptr<State> value, std::uint64_t version)
            : state(std::move(value)), epoch(version) {}
    public:
        unsigned pending() const noexcept { return state->pending.load(std::memory_order_acquire); }
    };
    explicit QtRequestContext(QObject* receiver) : state_(std::make_shared<State>(receiver)) {}
    QtRequestContext(const QtRequestContext&) = delete;
    QtRequestContext& operator=(const QtRequestContext&) = delete;
    ~QtRequestContext() { invalidate(); }

    Token capture() const {
        std::lock_guard lock(state_->mutex);
        return Token(state_, state_->epoch);
    }
    void next_generation() {
        std::lock_guard lock(state_->mutex);
        Q_ASSERT(!state_->receiver || QThread::currentThread() == state_->receiver->thread());
        ++state_->epoch;
    }
    void invalidate() {
        std::lock_guard lock(state_->mutex);
        Q_ASSERT(!state_->receiver || QThread::currentThread() == state_->receiver->thread());
        state_->receiver = nullptr;
        ++state_->epoch;
    }
    unsigned pending() const noexcept { return state_->pending.load(std::memory_order_acquire); }

    template <typename Function>
    static bool post(const Token& token, Function function) {
        auto state = token.state;
        std::lock_guard lock(state->mutex);
        if (!state->receiver || state->epoch != token.epoch) return false;
        // Invalidation cannot race invocation on an already-destroyed receiver.
        return QMetaObject::invokeMethod(state->receiver, [token, function = std::move(function)]() mutable {
            {
                std::lock_guard lock(token.state->mutex);
                if (!token.state->receiver || token.state->epoch != token.epoch) return;
            }
            // Receiver state/epoch changes happen on this same Qt thread.
            // Release the mutex before user code, which may emit/re-enter.
            function();
        }, Qt::QueuedConnection);
    }

    template <typename Function>
    void run(Function function) {
        struct Completion {
            std::shared_ptr<State> state;
            explicit Completion(std::shared_ptr<State> value) : state(std::move(value)) { ++state->pending; }
            ~Completion() { state->pending.fetch_sub(1, std::memory_order_release); }
        };
        auto completion = std::make_shared<Completion>(state_);
        std::thread([completion, function = std::move(function)]() mutable { function(); }).detach();
    }
};
} // namespace telegram_like::client::async
