#pragma once

#include <QObject>
#include <QWidget>
#include <functional>
#include <memory>
#include <vector>

namespace telegram_like::client::app_desktop {

struct NativeMediaTimestamp {
    int offset=0,length=0;
    qint64 position=0;
    QString label;
    qreal progress=0.; // Source chapter fractions use the whole-second duration.
};
// Plain-text counterpart of HistoryView::AddTimestampLinks and the overlay's
// refreshTimestampDividers. Rich entity exclusions belong to the provider.
std::vector<NativeMediaTimestamp> native_media_timestamps(const QString& text,qint64 duration);

class NativeMediaTimestampLabel final : public QWidget {
public:
    explicit NativeMediaTimestampLabel(QWidget* parent);
    ~NativeMediaTimestampLabel() override;
    void setText(QString text,int direction);
    QString text()const;
protected:
    void paintEvent(QPaintEvent*)override;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};

class NativeMediaVideoCaption final : public QWidget {
public:
    explicit NativeMediaVideoCaption(QWidget* parent);
    ~NativeMediaVideoCaption() override;
    void setCaption(QString text,qint64 duration);
    int heightForWidth(int width,int maximum);
    QRect timestampRect(int index)const;
    void cancelInteraction();
    std::function<void(qint64)> seekRequested;
protected:
    void resizeEvent(QResizeEvent*)override;
    void paintEvent(QPaintEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void leaveEvent(QEvent*)override;
private:
    int timestampAt(QPoint point)const;
    struct Impl;std::unique_ptr<Impl> impl_;
};

class NativeMediaChapterIndicator final : public QWidget {
public:
    explicit NativeMediaChapterIndicator(QWidget* parent);
    ~NativeMediaChapterIndicator() override;
    void showChapter(QString name,int direction);
    void reposition();
    void cancel();
protected:
    void paintEvent(QPaintEvent*)override;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};

// Source frame stepping is an fps-derived seek, with a 30fps fallback and
// 150ms repeat accumulation; it does not promise decoder frame-index accuracy.
class NativeMediaFrameStepper final : public QObject {
public:
    explicit NativeMediaFrameStepper(QObject* parent);
    ~NativeMediaFrameStepper() override;
    void request(int direction,qreal fps);
    void cancel();
    std::function<bool()> current;
    std::function<void(qint64)> seekRelative;
private:
    void flush();
    struct Impl;std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
