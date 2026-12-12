// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractButton>

namespace tbh::app {

// What a collapsed side panel leaves behind: a narrow strip along the canvas edge with the
// panel's title written along it and an arrow. Clicking it (or Space/Enter on it) opens the
// panel again. On the left edge the text reads upward; on the right edge, downward.
class SideStrip : public QAbstractButton
{
    Q_OBJECT

public:
    explicit SideStrip(Qt::Edge edge, QWidget *parent = nullptr);

    static constexpr int kWidth = 24;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    Qt::Edge m_edge;
};

} // namespace tbh::app
