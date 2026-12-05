#pragma once

#include "async/qt_request_context.h"
#include "backend/chat_backend.h"

#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {
struct ArchiveSearchContext {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::string scope;
    std::uint64_t generation = 0;
    bool operator==(const ArchiveSearchContext&) const = default;
};

struct ArchiveSearchState {
    QString query;
    QString error;
    std::vector<backend::MessageSearchEntry> results;
    int next_offset = 0;
    bool loading = false;
    bool has_more = false;
};

class ArchiveSearchController final : public QObject {
public:
    using Context = std::function<ArchiveSearchContext()>;
    ArchiveSearchController(QObject* parent, Context context);
    ~ArchiveSearchController() override;
    bool synchronize();
    void set_query(const QString& query);
    void submit();
    void refresh();
    void load_more();
    void cancel();
    [[nodiscard]] const ArchiveSearchState& state() const { return state_; }
    [[nodiscard]] unsigned pending() const noexcept { return requests_.pending(); }
    std::function<void()> changed;
    std::function<void()> scope_changed;

private:
    void request_page(int offset);
    void publish();
    Context context_;
    ArchiveSearchContext current_;
    ArchiveSearchState state_;
    QTimer debounce_;
    async::QtRequestContext requests_;
};
} // namespace telegram_like::client::app_desktop
