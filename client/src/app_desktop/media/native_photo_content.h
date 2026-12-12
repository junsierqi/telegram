#pragma once

#include "media/photo_item.h"

#include <QImage>
#include <QSize>

namespace telegram_like::client::backend {
struct AttachmentFetchResult;
}

namespace telegram_like::client::app_desktop {

// An empty bound retains original pixels. Only thumbnails request a bound.
QImage decode_owned_photo(const media::PhotoItem& photo, const backend::AttachmentFetchResult& fetched,
                          QSize bound = {});

} // namespace telegram_like::client::app_desktop
