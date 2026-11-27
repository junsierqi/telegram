#pragma once
#include "app_desktop/desktop_widgets.h"
#include <QElapsedTimer>
#include <QTimer>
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

class NativeBusinessHoursIllustration final : public QWidget {
public:
    explicit NativeBusinessHoursIllustration(QWidget* parent=nullptr);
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
    int frame_=0,scale_=0,frames_=1;
};
class NativeBusinessTimeFrame final : public QWidget {
public:
    explicit NativeBusinessTimeFrame(QWidget* parent=nullptr):QWidget(parent){setFixedHeight(200);}
protected:
    void paintEvent(QPaintEvent*)override;
};
} // namespace telegram_like::client::app_desktop
