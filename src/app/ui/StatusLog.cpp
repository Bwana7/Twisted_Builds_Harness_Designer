// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/StatusLog.h"

#include <QContextMenuEvent>
#include <QLocale>
#include <QMenu>
#include <QScrollBar>
#include <QTime>

namespace tbh::app {

StatusLog::StatusLog(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setReadOnly(true);
    setMaximumBlockCount(500);
    setLineWrapMode(QPlainTextEdit::WidgetWidth);
    setFrameShape(QFrame::NoFrame);
    setAccessibleName(tr("Status messages"));
    setPlaceholderText(tr("Messages appear here: what a command did, files opened and saved."));
}

void StatusLog::post(const QString &message)
{
    if (message.isEmpty())
        return;
    m_last = message;
    appendPlainText(QStringLiteral("%1  %2").arg(QLocale().toString(QTime::currentTime(), QLocale::ShortFormat), message));
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void StatusLog::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu *menu = createStandardContextMenu(event->pos());
    menu->addSeparator();
    menu->addAction(tr("Clear"), this, [this] {
        clear();
        m_last.clear();
    });
    menu->exec(event->globalPos());
    delete menu;
}

} // namespace tbh::app
