#pragma once
#include <QWidget>
#include <QString>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {
// Viewer-owned UI only. The caller supplies a committed path and current-owner
// guard; filesystem writes and platform folder operations remain outside it.
class NativeImageSavedToast final : public QWidget {
public:
    using Current = std::function<bool()>;
    using Reveal = std::function<bool(const QString&)>;
    static NativeImageSavedToast* showSaved(QWidget* viewer, const QString& path, Current, Reveal);
    static void dismissFor(QWidget* viewer);
    ~NativeImageSavedToast() override;
    [[nodiscard]] QString savedPath() const;

protected:
    bool eventFilter(QObject*, QEvent*) override;
    void paintEvent(QPaintEvent*) override;

private:
    explicit NativeImageSavedToast(QWidget*);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::app_desktop
