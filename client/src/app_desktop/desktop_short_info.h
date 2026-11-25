#pragma once

#include <QColor>
#include <QImage>
#include <QWidget>
#include <functional>
#include <vector>

class QVBoxLayout;
class QMenu;

namespace telegram_like::client::app_desktop {

struct NativeShortInfoField {
    QString label,value,copyLabel;
    bool multiline=false;
    QString copyValue;
    bool operator==(const NativeShortInfoField&)const=default;
};
struct NativeShortInfoData {
    QString name,status;
    std::vector<QImage> photos;
    int index=0;
    std::vector<NativeShortInfoField> fields;
    QColor background{44,51,61},text{Qt::white},muted{255,255,255,128},statusInk{255,255,255,192};
    bool operator==(const NativeShortInfoData&)const=default;
};

// PeerShortInfoBox's content. The caller supplies its owned scroll area, footer
// and guarded account data; this widget never fetches or mutates a provider.
class NativeShortInfoContent final : public QWidget {
public:
    explicit NativeShortInfoContent(NativeShortInfoData data,QWidget* parent=nullptr);
    void setData(NativeShortInfoData data);
    void setScrollTop(int top);
    [[nodiscard]] int photoIndex()const{return index_;}
    [[nodiscard]] int photoCount()const{return int(data_.photos.size());}
    [[nodiscard]] QRect nameRect()const;
    [[nodiscard]] QRect statusRect()const;
    std::function<bool()> contextValid;
    std::function<void(QString)> copyRequested;
    std::function<void(QMenu*)> configureMenu;
protected:
    void paintEvent(QPaintEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseDoubleClickEvent(QMouseEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void leaveEvent(QEvent*)override;
private:
    void rebuildFields();
    void movePhoto(int delta);
    NativeShortInfoData data_;
    QWidget* fields_=nullptr;
    QVBoxLayout* layout_=nullptr;
    int index_=0,scrollTop_=0;
};

} // namespace telegram_like::client::app_desktop
