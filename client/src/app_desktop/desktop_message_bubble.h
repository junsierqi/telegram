#pragma once

#include <QBrush>
#include <QColor>
#include <QPoint>
#include <QRect>

class QPainter;

namespace telegram_like::client::app_desktop {

// Shared native background geometry, artwork and shadow. Text/media/footer
// remain the caller's responsibility.
void paintNativeMessageBubble(QPainter& painter,const QRect& rectangle,bool outgoing,
    bool attachedPrevious,bool attachedNext,bool tail,const QBrush& background);
void paintNativeShortcutSent(QPainter& painter,QPoint position,const QColor& color);

} // namespace telegram_like::client::app_desktop
