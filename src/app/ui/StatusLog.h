// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QPlainTextEdit>

namespace tbh::app {

// The Status panel: messages for the user (what a command did, files opened and saved,
// autosave trouble), one per line with the time, newest at the bottom. Read-only; the
// context menu copies or clears. Keeps the last 500.
class StatusLog : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit StatusLog(QWidget *parent = nullptr);

    void post(const QString &message);
    QString lastMessage() const { return m_last; }

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    QString m_last;
};

} // namespace tbh::app
