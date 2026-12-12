// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SideStrip.h"

#include <QPainter>
#include <QPainterPath>
#include <QStyleOption>

namespace tbh::app {

SideStrip::SideStrip(Qt::Edge edge, QWidget *parent)
    : QAbstractButton(parent)
    , m_edge(edge)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
}

QSize SideStrip::sizeHint() const
{
    return {kWidth, fontMetrics().horizontalAdvance(text()) + 3 * kWidth + (icon().isNull() ? 0 : 16)};
}

QSize SideStrip::minimumSizeHint() const
{
    return {kWidth, 2 * kWidth};
}

void SideStrip::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette &pal = palette();
    const bool hot = underMouse() || hasFocus();
    p.fillRect(rect(), hot ? pal.color(QPalette::Midlight) : pal.color(QPalette::Button));
    // A line between the strip and the canvas.
    p.setPen(QPen(pal.color(QPalette::Mid), 1));
    const qreal inner = m_edge == Qt::LeftEdge ? width() - 0.5 : 0.5;
    p.drawLine(QPointF(inner, 0), QPointF(inner, height()));

    // The arrow points to where the panel opens: right from the left edge, left from the right.
    const qreal cx = width() / 2.0;
    const qreal cy = kWidth / 2.0 + 2;
    const qreal dir = m_edge == Qt::LeftEdge ? 1 : -1;
    QPainterPath arrow;
    arrow.moveTo(cx - 3 * dir, cy - 5);
    arrow.lineTo(cx + 3 * dir, cy);
    arrow.lineTo(cx - 3 * dir, cy + 5);
    p.setPen(QPen(pal.color(QPalette::ButtonText), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(arrow);

    // An icon, if any (e.g. the worst problem's), under the arrow; then the title along the strip.
    qreal top = kWidth + 6;
    if (!icon().isNull()) {
        icon().paint(&p, QRect(int(cx) - 7, int(top) - 2, 14, 14));
        top += 16;
    }
    p.save();
    p.setPen(pal.color(QPalette::ButtonText));
    const QRectF along(0, 0, height() - top, width());
    if (m_edge == Qt::LeftEdge) {
        p.translate(0, height());
        p.rotate(-90);
        p.drawText(along, Qt::AlignRight | Qt::AlignVCenter, text()); // reads upward, ends near the arrow
    } else {
        p.translate(width(), top);
        p.rotate(90);
        p.drawText(along, Qt::AlignLeft | Qt::AlignVCenter, text());
    }
    p.restore();
}

} // namespace tbh::app
