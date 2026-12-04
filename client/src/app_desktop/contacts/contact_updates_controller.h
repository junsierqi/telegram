#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {
struct ContactUpdateContext {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::string scope;
    std::uint64_t generation = 0;
    bool operator==(const ContactUpdateContext&) const = default;
};

class ContactUpdatesController final : public QObject {
public:
    using Result = backend::ContactListResult;
    using Context = std::function<ContactUpdateContext()>;
    using Apply = std::function<void(const Result&)>;

    ContactUpdatesController(QObject* parent, Context context, Apply apply);
    void request_refresh();
    void note_local_apply();
    void observe(QObject* owner, std::function<bool()> valid, std::function<bool()> ready, Apply apply);
    void poll();
    std::function<void()> scope_changed;

private:
    struct Observer {
        QPointer<QObject> owner;
        std::function<bool()> valid;
        std::function<bool()> ready;
        Apply apply;
    };
    void update_context();
    void publish_observers(const Result& result, const ContactUpdateContext& context);
    [[nodiscard]] bool ready();

    Context context_;
    Apply apply_;
    ContactUpdateContext current_;
    std::vector<Observer> observers_;
    QTimer timer_;
    QTimer retry_;
    std::uint64_t sequence_ = 0;
    std::uint64_t local_generation_ = 0;
    std::uint64_t request_generation_ = 0;
    bool dirty_ = false;
    bool pending_ = false;
};
} // namespace telegram_like::client::app_desktop
