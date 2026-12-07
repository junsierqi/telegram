#pragma once

#include "backend/chat_backend.h"

#include <QObject>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {
struct SavedGroupsContext {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::string scope;
    std::uint64_t generation = 0;
    bool operator==(const SavedGroupsContext&) const = default;
};

// These subsets never enter the account ChatStore or its synchronization cursors.
class SavedGroupsController final : public QObject {
public:
    using Context = std::function<SavedGroupsContext()>;
    SavedGroupsController(QObject* parent, Context context, std::function<void()> changed);

    void open();
    void close();
    void synchronize();
    void refresh_groups();
    void load_more_groups();
    void select_group(const std::string& group_id);
    void refresh_history();
    void load_older();

    [[nodiscard]] bool is_open() const { return open_; }
    [[nodiscard]] bool groups_loading() const;
    [[nodiscard]] bool history_loading() const;
    [[nodiscard]] const backend::SavedMessageGroupsResult& groups() const { return groups_; }
    [[nodiscard]] const backend::SavedMessageGroupHistoryResult& history() const { return history_; }
    [[nodiscard]] const std::string& selected_group_id() const { return selected_; }
    [[nodiscard]] const std::string& groups_error() const { return groups_error_; }
    [[nodiscard]] const std::string& history_error() const { return history_error_; }

private:
    enum class Request { None, Refresh, RefreshMore, More };
    void clear();
    void clear_refresh();
    bool update_context();
    void pump();
    void accept_groups(backend::SavedMessageGroupsResult result, const std::string& before);
    void accept_history(backend::SavedMessageGroupHistoryResult result, const std::string& before,
                        bool refreshing);

    Context context_;
    std::function<void()> changed_;
    SavedGroupsContext owner_;
    backend::SavedMessageGroupsResult groups_;
    backend::SavedMessageGroupHistoryResult history_;
    backend::SavedMessageGroupHistoryResult refreshing_history_;
    std::set<std::string> group_cursors_;
    std::set<std::string> history_cursors_;
    std::set<std::string> refresh_cursors_;
    std::size_t refresh_target_ = 0;
    std::string selected_;
    std::string groups_error_;
    std::string history_error_;
    std::uint64_t groups_epoch_ = 0;
    std::uint64_t history_epoch_ = 0;
    Request groups_request_ = Request::None;
    Request history_request_ = Request::None;
    bool open_ = false;
    bool pending_ = false;
    bool pending_history_ = false;
};
} // namespace telegram_like::client::app_desktop
