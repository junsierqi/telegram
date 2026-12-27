#include "app_desktop/sharing/story_album_sharing_controller.h"

namespace telegram_like::client::app_desktop {

StoryAlbumSharingController::StoryAlbumSharingController(QObject* parent,
    std::shared_ptr<backend::ChatBackend> provider, std::string owner, std::string album,
    std::function<bool()> context_valid)
    : LinkSharingController(parent, std::move(provider), Domain::StoryAlbum,
          std::move(owner), std::move(album), std::move(context_valid)) {
}

} // namespace telegram_like::client::app_desktop
