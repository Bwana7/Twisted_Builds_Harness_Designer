// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers shared by the canvas tests: finding blank canvas and driving a context menu.

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsView>
#include <QMenu>
#include <QTimer>

#include <optional>

namespace tbh::app::canvastest {

// A viewport point with no item within `margin` pixels, or nothing if the view is full.
inline std::optional<QPoint> blankViewPoint(QGraphicsView &view, int margin = 20)
{
    const QRect area = view.viewport()->rect().adjusted(margin, margin, -margin, -margin);
    for (int y = area.top(); y <= area.bottom(); y += margin) {
        for (int x = area.left(); x <= area.right(); x += margin) {
            const QPoint p(x, y);
            if (view.items(QRect(p - QPoint(margin, margin), QSize(2 * margin, 2 * margin))).isEmpty())
                return p;
        }
    }
    return std::nullopt;
}

// Opens the context menu at viewport point `pos` and returns its action texts (separators
// left out). If `choose` names one of them, it is triggered as a click would (the menu
// closes first); otherwise the menu just closes.
inline QStringList contextMenuAt(QGraphicsView &view, const QPoint &pos, const QString &choose = {})
{
    QStringList texts;
    QTimer::singleShot(0, &view, [&texts, choose] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
            return;
        QAction *chosen = nullptr;
        for (QAction *action : menu->actions()) {
            if (action->isSeparator())
                continue;
            texts << action->text();
            if (!choose.isEmpty() && action->text() == choose)
                chosen = action;
        }
        menu->hide();
        if (chosen)
            chosen->trigger();
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, pos, view.viewport()->mapToGlobal(pos));
    QApplication::sendEvent(view.viewport(), &event);
    return texts;
}

} // namespace tbh::app::canvastest
