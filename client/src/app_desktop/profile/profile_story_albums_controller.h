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
    ProfileStoryAlbumsController(QDialog* page, ProfileStoriesController* grid,
        std::shared_ptr<backend::ChatBackend> provider, std::string actor,
        std::function<bool()> context_valid, std::function<bool()> interaction_valid);
    void refresh();
    [[nodiscard]] backend::StoryAlbums snapshot() const;
    [[nodiscard]] bool pending() const { return pending_; }
    std::function<void(QMenu*)> configure_menu;

private:
    [[nodiscard]] bool valid() const;
    void render();
    void load(std::optional<std::vector<std::string>> order = {});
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
    std::function<bool()> context_valid_;
    std::function<bool()> interaction_valid_;
    backend::StoryAlbums snapshot_;
    std::vector<std::string> draft_;
    QString error_;
    bool pending_ = false;
    bool refresh_requested_ = false;
    bool resetting_ = false;
    bool closed_ = false;
};
} // namespace telegram_like::client::app_desktop
