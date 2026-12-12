#pragma once

#include "downloads/download_storage.h"
#include "media/attachment_item.h"
#include "transfers/attachment_download.h"

#include <memory>
#include <optional>

namespace telegram_like::client::downloads {
struct StagedAttachmentDownload {
    transfers::AttachmentDownloadResult transfer;
    std::shared_ptr<StagedDownload> output;
    bool legacy_full_fetch = false;
};
// Run on the worker. Only successful output is handed to receiver; the caller
// must accept its account/task context on that thread before committing it.
StagedAttachmentDownload stage_attachment_download(backend::ChatBackend&, const std::string& attachment_id,
                                                   QString directory, QString filename, QString selected_path,
                                                   QThread* receiver, std::stop_token = {},
                                                   transfers::AttachmentDownloadProgress = {},
                                                   std::optional<media::AttachmentItem> expected = {});
} // namespace telegram_like::client::downloads
