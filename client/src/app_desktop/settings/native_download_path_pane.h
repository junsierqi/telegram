#pragma once

#include "downloads/download_preferences.h"

#include <QWidget>

#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

class NativeDownloadPathPane final : public QWidget {
public:
    using FolderResult = std::function<void(QString)>;

    explicit NativeDownloadPathPane(downloads::DownloadPreferences preferences, bool system_available,
                                    QWidget* parent = nullptr);
    ~NativeDownloadPathPane() override;

    [[nodiscard]] downloads::DownloadPreferences preferences() const;
    [[nodiscard]] bool pending() const;
    void setError(QString message);

    std::function<void(QString, FolderResult)> chooseDirectory;
    std::function<bool()> valid;
    std::function<void()> changed;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
