#pragma once
#include <QWidget>
#include <QImage>
#include <QStringList>
#include <QMap>
#include <QVector>
#include <functional>
#include <memory>
#include <optional>
class QScrollArea;
class QToolButton;
class QAbstractButton;
class QIcon;

namespace telegram_like::client::app_desktop {

// Promo pages share the source TopBar cover, including its original 2D fallbacks.
class NativePromoCover final : public QWidget {
public:
    enum class Kind { Premium,Stars,Business };
    explicit NativePromoCover(Kind kind,QWidget* parent=nullptr);
    bool subscribed=false;
    int expandedHeight=238;
    int naturalHeight(int width) const;
protected:
    void paintEvent(QPaintEvent*) override;
private:
    Kind kind_;
};
// Same native keyboard/ripple primitive, with the source Stars solid style.
QAbstractButton* createNativeStarsTopUpButton(QWidget* parent);
QImage nativePromoCreditStar(int height,qreal dpr);
QWidget* createNativePromoDivider(QWidget* parent);
QWidget* createNativePromoDivider(QWidget* parent,bool bottomShadow);
QString nativePromoSourceLabel(const char* key);
QIcon nativePromoSourceIcon(const QString& symbol,const QColor& color);
QImage nativeBusinessMoreArrow(qreal dpr,const QColor& color);

// Provider-formatted display values; this model grants no purchase capability.
struct NativePremiumSubscriptionOption {
    QString id;
    int months=0;
    QString monthlyCost,totalCost,previousTotal,discount;
};

// Offline source content is independent of account billing capabilities.
class NativePremiumPage final : public QWidget {
public:
    enum class Mode { Premium,Business };
    explicit NativePremiumPage(QWidget* parent=nullptr,QScrollArea* scroll=nullptr,
                               QToolButton* back=nullptr,QToolButton* close=nullptr,
                               Mode mode=Mode::Premium);
    ~NativePremiumPage() override;
    void setSubscribed(bool subscribed);
    void setSubscriptionOptions(QVector<NativePremiumSubscriptionOption> options,
                                bool purchaseAvailable=false);
    QString selectedSubscriptionId() const;
    Mode mode() const;
    // Ownership follows the page; replaced sections and their callbacks retire.
    void setExtraSection(QWidget* section);
    std::function<void(const QString&)> subscriptionSelected;
    std::function<void(const NativePremiumSubscriptionOption&)> subscriptionRequested;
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
