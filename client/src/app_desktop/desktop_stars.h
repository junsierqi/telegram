#pragma once
#include <QWidget>
#include <QColor>
#include <QDateTime>
#include <QVector>
#include <functional>
#include <memory>
#include <optional>
class QScrollArea;
class QToolButton;
namespace telegram_like::client::app_desktop {
QString nativeStarsShortBalance(qint64 value);
QString nativeStarsExactAmount(qint64 whole,int nano,bool showPlus=false);
// Desktop presentation primitives. No fixture/provider or wire DTO dependency.
struct NativeStarsRevenueSeries {QString id,name;QColor color;QVector<qint64> values;bool hidden=false;};
struct NativeStarsRevenuePresentation {
    QString available,current,total,availableUsd,currentUsd,totalUsd,buyAdsUrl,learnUrl;
    qint64 availableWhole=0,minimum=1000,maximum=1000000000,nowSeconds=0;
    bool withdrawalEnabled=false;
    QDateTime nextWithdrawalAt;
    QVector<qint64> dates;
    QVector<NativeStarsRevenueSeries> series;
};
class NativeStarsStatisticsView final:public QWidget {
public:
    explicit NativeStarsStatisticsView(QWidget* parent=nullptr);
    ~NativeStarsStatisticsView() override;
    void setPresentation(NativeStarsRevenuePresentation value);
    void setState(bool loading,QString error={});
    void setError(QString error);
    std::function<void(qint64)> withdrawRequested;
    std::function<void()> buyAdsRequested,copyAdsRequested,learnRequested,retryRequested;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct NativeStarsAffiliateProgramPresentation {
    QString id,name,commission,duration;
};
class NativeStarsAffiliateView final:public QWidget {
public:
    explicit NativeStarsAffiliateView(QWidget* parent=nullptr);
    ~NativeStarsAffiliateView() override;
    void setPrograms(bool joined,QVector<NativeStarsAffiliateProgramPresentation> programs,bool known,bool loading,QString error={});
    void setSort(int sort);
    QWidget* section(bool joined)const;
    std::function<void(QString,bool)> programRequested;
    std::function<void(QString,QPoint)> contextRequested;
    std::function<void()> sortRequested;
    std::function<void(bool)> retryRequested;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NativeStarsPage final:public QWidget {
public:
    explicit NativeStarsPage(QWidget* parent=nullptr,QScrollArea* scroll=nullptr,
                             QToolButton* back=nullptr,QToolButton* close=nullptr);
    ~NativeStarsPage() override;
    bool setBalance(std::optional<qint64> value);
    std::optional<qint64> balance() const;
    void setCapabilities(bool statistics,bool earn);
    void setHistoryContent(QWidget* content);
    std::function<void()> backRequested,closeRequested,topUpRequested,giftRequested,statisticsRequested,earnRequested;
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::app_desktop
