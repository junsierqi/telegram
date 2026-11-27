#pragma once
#include <QWidget>
#include <QStringList>
#include <QMap>
#include <functional>
#include <memory>
#include <optional>
class QScrollArea;
class QToolButton;

namespace telegram_like::client::app_desktop {

// Offline source content is independent of account billing capabilities.
class NativePremiumPage final : public QWidget {
public:
    explicit NativePremiumPage(QWidget* parent=nullptr,QScrollArea* scroll=nullptr,
                               QToolButton* back=nullptr,QToolButton* close=nullptr);
    ~NativePremiumPage() override;
    void setSubscribed(bool subscribed);
    QStringList featureIds() const;
    std::function<void()> backRequested;
    std::function<void()> closeRequested;
    std::function<void(const QString&)> featureRequested;
protected:
    void resizeEvent(QResizeEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The media region remains unavailable until a provider supplies demo media.
// No remote document, billing price or subscription result is synthesized.
class NativePremiumFeaturePreview final : public QWidget {
public:
    explicit NativePremiumFeaturePreview(QString feature,QWidget* parent=nullptr);
    ~NativePremiumFeaturePreview() override;
    bool setFeature(const QString& feature);
    QString featureId() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source fallback/config values describe the promo UI, not provider authority.
class NativePremiumDetailsList final : public QWidget {
public:
    explicit NativePremiumDetailsList(QString feature,QWidget* parent=nullptr,
                                      QScrollArea* scroll=nullptr);
    ~NativePremiumDetailsList() override;
    static bool supports(const QString& feature);
    QString featureId() const;
    QString title() const;
    int rowCount() const;
    QSize sizeHint() const override;
    void setLimitOverrides(QMap<QString,int> values,
                           std::optional<int> availableAccountLimit=std::nullopt);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
