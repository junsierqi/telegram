#pragma once

#include "files/prepared_file_content.h"
#include <memory>
#include <utility>

namespace telegram_like::client::app_desktop {

// Metadata copies share an immutable cache entry. Replacing this entry is an
// explicit media change; view counts and captions do not restart its decoder.
struct NativeStoryVideoAsset final {
    using Content = ::telegram_like::client::files::PreparedFileContent;

    NativeStoryVideoAsset(Content bytes,QString name)
        :content(std::move(bytes)),filename(std::move(name)){}
    const Content content;
    const QString filename;
};

struct NativeStoryVideo final {
    NativeStoryVideo(std::shared_ptr<const NativeStoryVideoAsset> bytes,bool isSilent)
        :cached(std::move(bytes)),silent(isSilent){}
    std::shared_ptr<const NativeStoryVideoAsset> cached;
    bool silent;
    bool operator==(const NativeStoryVideo&)const=default;
};

[[nodiscard]] bool native_valid_story_video(const NativeStoryVideo& video);
// Copies the cached original, never a selected path or a decoded poster.
// A failed write leaves an existing destination intact.
[[nodiscard]] bool native_save_story_video(const NativeStoryVideoAsset& video,
    const QString& path,QString* error=nullptr);

} // namespace telegram_like::client::app_desktop
