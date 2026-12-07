#pragma once

#include "backend/chat_backend.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <functional>
#include <memory>
#include <vector>

class QDialog;
class QLabel;
class QPushButton;
class QWidget;

namespace telegram_like::client::app_desktop {

class NativeStoriesPhotoGrid;

// Production profile projection. Preview metadata remains in the preview provider.
class ProfileStoriesController final : public QObject {
public:
    ProfileStoriesController(QDialog* page, std::shared_ptr<backend::ChatBackend> provider,
        std::string actor, std::function<bool()> context_valid);
    void refresh();
    std::function<void(const backend::StoryItem&)> open_story;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void load(bool append);
    void update_geometry();

    QPointer<QDialog> page_;
    QPointer<QWidget> section_;
    QPointer<NativeStoriesPhotoGrid> grid_;
    QPointer<QLabel> status_;
    QPointer<QPushButton> more_;
    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_;
    std::function<bool()> context_valid_;
    std::vector<backend::StoryItem> stories_;
    std::vector<QImage> photos_;
    std::string next_before_;
    bool pending_ = false;
    bool refresh_requested_ = false;
    bool retry_append_ = false;
};

} // namespace telegram_like::client::app_desktop
