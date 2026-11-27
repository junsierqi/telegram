#pragma once
#include "app_desktop/desktop_widgets.h"
#include <QElapsedTimer>
#include <QTimer>
#include <QDateTime>
#include <QSet>
#include <functional>

namespace telegram_like::client::app_desktop {

// UI draft model only; server acceptance must be supplied by a real provider.
struct NativeBusinessInterval {
    int start=0,end=0; // Minutes from Monday, or from a day in day editors.
    bool operator==(const NativeBusinessInterval&) const = default;
};
using NativeBusinessIntervals=QVector<NativeBusinessInterval>;
struct NativeBusinessHoursDraft {
    bool enabled=false;
    NativeBusinessIntervals week;
    QString timezone;
    bool operator==(const NativeBusinessHoursDraft&) const = default;
};
struct NativeBusinessTimezone {
    QString id,name;
    int utcOffset=0; // Seconds, supplied by the provider, not inferred from ID.
};
NativeBusinessIntervals nativeBusinessNormalize(NativeBusinessIntervals intervals,bool weekly=false);
NativeBusinessIntervals nativeBusinessDay(const NativeBusinessIntervals& week,int day);
NativeBusinessIntervals nativeBusinessReplaceDay(const NativeBusinessIntervals& week,int day,NativeBusinessIntervals replacement);
bool nativeBusinessFullDay(const NativeBusinessIntervals& intervals);
bool nativeBusinessCanAdd(const NativeBusinessIntervals& intervals);
NativeBusinessIntervals nativeBusinessAddInterval(NativeBusinessIntervals intervals);
QString nativeBusinessLabel(const char* key);
QString nativeBusinessTime(int minute,bool explicitNextDay=false);
QString nativeBusinessDayStatus(const NativeBusinessIntervals& intervals);
QString nativeBusinessTimezoneName(const NativeBusinessTimezone& zone);
QString nativeBusinessCount(const char* key,int count);
QString nativeBusinessDateTime(QDateTime value,QDate today=QDate::currentDate());
QVector<int> nativeBusinessPeriods(int current);

// Separate category flags from provider-owned opaque user identifiers.
enum class NativeBusinessChatType { NewChats,ExistingChats,Contacts,NonContacts };
QString nativeBusinessChatKey(NativeBusinessChatType type);
QString nativeBusinessChatName(NativeBusinessChatType type);
QPixmap nativeBusinessCategoryAvatar(NativeBusinessChatType type,qreal dpr=1.);
QIcon nativeBusinessActionIcon(const QString& key,const QColor& color,qreal dpr=1.);
QIcon nativeBusinessRecipientAction(bool include,qreal dpr=1.);
struct NativeBusinessChats {
    QSet<NativeBusinessChatType> types;
    QStringList users;
    bool empty()const{return types.empty()&&users.empty();}
    bool operator==(const NativeBusinessChats&)const=default;
};
struct NativeBusinessRecipients {
    bool allExcept=true;
    NativeBusinessChats included,excluded;
    void setChats(bool include,NativeBusinessChats value);
    void normalize();
    bool operator==(const NativeBusinessRecipients&)const=default;
};
enum class NativeBusinessSchedule { Always,OutsideHours,Custom };
struct NativeBusinessAutomationDraft {
    bool enabled=false,offlineOnly=false;
    int days=7;
    NativeBusinessSchedule schedule=NativeBusinessSchedule::Always;
    qint64 start=0,end=0; // milliseconds, matching NativeDateTimeDialog
    NativeBusinessRecipients recipients;
    void normalize(qint64 now=QDateTime::currentMSecsSinceEpoch());
    bool operator==(const NativeBusinessAutomationDraft&)const=default;
};
qint64 nativeBusinessMinimumDate();
qint64 nativeBusinessMaximumDate();
QWidget* nativeBusinessPanel(QWidget* parent=nullptr,bool bottomShadow=true);
QWidget* nativeBusinessCover(const QString& illustration,const QString& text,QWidget* parent=nullptr);
QWidget* nativeBusinessAbout(const QString& text,QMargins padding=QMargins(22,8,22,16),bool bottomShadow=true,QWidget* parent=nullptr);
class NativeBusinessContent final:public QWidget {
public:using QWidget::QWidget;QSize sizeHint()const override;
};

class NativeBusinessRecipientRow final:public QWidget {
public:
    explicit NativeBusinessRecipientRow(QString name,QPixmap avatar,QWidget* parent=nullptr);
    std::function<void()> removeRequested;
protected:
    void paintEvent(QPaintEvent*)override;
    void resizeEvent(QResizeEvent*)override;
private:
    QString name_;QPixmap avatar_;QAbstractButton* remove_;
};

// The caller injects its existing native toggle. The right70px is a separate hit
// target, matching settingsWorkingHoursWeek rather than toggling on row clicks.
class NativeBusinessWeekRow final : public QPushButton {
public:
    explicit NativeBusinessWeekRow(QString day,QAbstractButton* toggle,QWidget* parent=nullptr);
    void setIntervals(const NativeBusinessIntervals& intervals);
    QAbstractButton* toggle()const{return toggle_;}
    QString status()const{return status_;}
protected:
    void paintEvent(QPaintEvent*)override;
    void resizeEvent(QResizeEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void hideEvent(QHideEvent*)override;
private:
    QAbstractButton* toggle_;
    QWidget* toggleArea_;
    QString status_;
    NativeRippleAnimation ripple_;
};

class NativeBusinessIllustration : public QWidget {
public:
    explicit NativeBusinessIllustration(QString key,QWidget* parent=nullptr);
    int frame()const{return frame_;}
protected:
    void showEvent(QShowEvent*)override;
    void hideEvent(QHideEvent*)override;
    void paintEvent(QPaintEvent*)override;
private:
    void finish();
    QTimer timer_;
    QElapsedTimer elapsed_;
    QImage atlas_;
    QString key_;
    int frame_=0,scale_=0,frames_=1;
};
class NativeBusinessHoursIllustration final:public NativeBusinessIllustration {
public:explicit NativeBusinessHoursIllustration(QWidget* parent=nullptr):NativeBusinessIllustration("hours",parent){setObjectName("businessHoursIllustration");}
};
class NativeBusinessTimeFrame final : public QWidget {
public:
    explicit NativeBusinessTimeFrame(QWidget* parent=nullptr):QWidget(parent){setFixedHeight(200);}
protected:
    void paintEvent(QPaintEvent*)override;
};
} // namespace telegram_like::client::app_desktop
