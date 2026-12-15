#pragma once

#include "app_desktop/tests/template_photo_batch_smoke.h"
#include <QRect>
#include <QVector>

namespace telegram_like::client::app_desktop {
class BubbleListView;

struct TemplatePhotoAlbumSmokeActions {
    TemplatePhotoBatchSmokeActions templates;
    BubbleListView* history = nullptr;
    std::function<void()> open_peer;
    std::function<QWidget*()> viewer_window;
    std::function<void()> delete_selected;
    std::function<QVector<QRect>(QWidget*)> preview_tiles;
};

void verify_template_photo_album(const TemplatePhotoAlbumSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
