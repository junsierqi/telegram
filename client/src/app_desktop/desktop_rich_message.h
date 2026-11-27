#pragma once

#include "app_desktop/desktop_widgets.h"

namespace telegram_like::client::app_desktop {

// Shared display primitive, not a message store or a service response.
// Folding changes the view; editors must use messageState(), not richState().
class NativeRichMessageBody final:public NativeTaggedTextEdit {
public:
    explicit NativeRichMessageBody(QWidget* parent=nullptr);
    void setMessageState(NativeRichTextState state,bool outgoing);
    const NativeRichTextState& messageState()const{return state_;}
    void refreshMessagePalette();
    int heightForWidth(int width)const override;
    QSize sizeHint()const override;
    QSize minimumSizeHint()const override;
    std::function<void(QString)> linkActivated;
    std::function<void(QPoint)> messageContextMenuRequested;
    std::function<void(int)> heightChanged;
protected:
    void resizeEvent(QResizeEvent* event)override;
    void mousePressEvent(QMouseEvent* event)override;
    void mouseReleaseEvent(QMouseEvent* event)override;
    void mouseMoveEvent(QMouseEvent* event)override;
    void contextMenuEvent(QContextMenuEvent* event)override;
private:
    bool contextValid()const;
    QString linkAt(QPoint point)const;
    void syncHeight();
    NativeRichTextState state_;
    bool outgoing_=false,measuring_=false,palette_updating_=false;
    QString pressed_link_;
    QPoint pressed_point_;
    quint64 pressed_revision_=0;
};

} // namespace telegram_like::client::app_desktop
