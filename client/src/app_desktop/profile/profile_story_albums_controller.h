#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <QPoint>
#include <QString>
#include <optional>
#include <QPointer>
#include <functional>
#include <memory>
#include <vector>

class QDialog;
class QLabel;
class QMenu;
class QPushButton;

namespace telegram_like::client::app_desktop {
class NativeStoryAlbumTabs;
class ProfileStoriesController;

class ProfileStoryAlbumsController final : public QObject {
public:
    using Completion = std::function<void(QString)>;
    using SaveName = std::function<void(QString, Completion)>;
    using SaveMembers = std::function<void(std::vector<std::string>, Completion)>;
    using DeleteAlbum = std::function<void(Completion)>;

    ProfileStoryAlbumsController(QDialog* page, ProfileStoriesController* grid,
        std::shared_ptr<backend::ChatBackend> provider, std::string actor,
        std::function<bool()> context_valid, std::function<bool()> interaction_valid,
        std::string owner = {}, bool preserve_album_selection = false);
    void refresh();
    [[nodiscard]] backend::StoryAlbums snapshot() const;
    [[nodiscard]] bool pending() const { return pending_; }
    std::function<void(QMenu*)> configure_menu;
    std::function<void(QMenu*, const QString&, const QString&, std::function<void()>)> add_menu_action;
    std::function<void(QString, bool, SaveName)> show_name;
    std::function<void(QString, std::vector<std::string>, SaveMembers)> show_members;
    std::function<void(QString, DeleteAlbum)> confirm_delete;
    std::function<void(std::string)> share_album;

private:
    [[nodiscard]] bool valid() const;
    void render();
    void load(std::optional<std::vector<std::string>> order = {},
        std::optional<backend::StoryAlbumMutation> mutation = {}, Completion complete = {});
    void request_name(const QString& id);
    void request_members(const QString& id);
    void request_delete(const QString& id);
    void cancel_draft();
    void show_menu(const QString& id, QPoint position);
    void apply_reorder();

    QPointer<QDialog> page_;
    QPointer<ProfileStoriesController> grid_;
    QPointer<NativeStoryAlbumTabs> tabs_;
    QPointer<QLabel> status_;
    QPointer<QPushButton> retry_;
    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_;
    std::string owner_;
    std::function<bool()> context_valid_;
    std::function<bool()> interaction_valid_;
    backend::StoryAlbums snapshot_;
    std::vector<std::string> draft_;
    QString error_;
    bool pending_ = false;
    bool write_uncertain_ = false;
    bool refresh_requested_ = false;
    bool resetting_ = false;
    bool closed_ = false;
    bool preserve_album_selection_ = false;
};
} // namespace telegram_like::client::app_desktop
