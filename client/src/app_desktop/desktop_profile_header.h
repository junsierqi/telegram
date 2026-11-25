#pragma once

#include <QLabel>
#include <QObject>
#include <QRect>
#include <functional>
#include <memory>

class QScrollArea;

namespace telegram_like::client::app_desktop {

// Pinned Stories::MakeMyProfile uses Profile::TopBar::Source::Stories.
namespace profile_header {
inline constexpr int minimumHeight=56,maximumHeight=184;
[[nodiscard]] double progress(int height);
[[nodiscard]] QRect userpicGeometry(int width,int height);
[[nodiscard]] int wheelTarget(int current,int maximum,int delta,int single);
}

// Keep the complete selectable/copyable identity; elide only its unselected paint.
class NativeProfileHeaderLabel final : public QLabel {
public:
    using QLabel::QLabel;
protected:
    void paintEvent(QPaintEvent* event) override;
};

class NativeProfileHeader final : public QObject {
public:
    struct Controls {
        QWidget* cover=nullptr;
        QLabel* avatar=nullptr;
        QLabel* title=nullptr;
        QLabel* status=nullptr;
        QWidget* back=nullptr;
        QWidget* edit=nullptr;
        QWidget* close=nullptr;
    };
    NativeProfileHeader(QScrollArea* scroll,Controls controls,
        std::function<void(int)> overlayTop,QObject* parent);
    ~NativeProfileHeader() override;
    void refresh();
protected:
    bool eventFilter(QObject* watched,QEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
