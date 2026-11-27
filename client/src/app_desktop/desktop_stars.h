#pragma once
#include <QWidget>
#include <functional>
#include <memory>
#include <optional>
class QScrollArea;
class QToolButton;
namespace telegram_like::client::app_desktop {
QString nativeStarsShortBalance(qint64 value);
class NativeStarsPage final:public QWidget {
public:
    explicit NativeStarsPage(QWidget* parent=nullptr,QScrollArea* scroll=nullptr,
                             QToolButton* back=nullptr,QToolButton* close=nullptr);
    ~NativeStarsPage() override;
    bool setBalance(std::optional<qint64> value);
    std::optional<qint64> balance() const;
    void setCapabilities(bool statistics,bool earn);
    std::function<void()> backRequested,closeRequested,topUpRequested,giftRequested,statisticsRequested,earnRequested;
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::app_desktop
