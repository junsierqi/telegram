#pragma once

#include "app_desktop/sharing/link_sharing_controller.h"

namespace telegram_like::client::app_desktop {

// Preserve the established Story entry and its inherited result/callback types.
class StoryAlbumSharingController final : public LinkSharingController {
public:
    StoryAlbumSharingController(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        std::string owner, std::string album, std::function<bool()> context_valid);
};

} // namespace telegram_like::client::app_desktop
