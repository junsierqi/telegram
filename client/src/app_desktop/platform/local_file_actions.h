#pragma once

#include "downloads/file_launch_policy.h"

namespace telegram_like::client::app_desktop::platform {

bool open_local_file(downloads::FileOpenAction action, const QString& path);
bool show_local_file_in_folder(const QString& path);
void postprocess_downloaded_file(const QString& path);

} // namespace telegram_like::client::app_desktop::platform
