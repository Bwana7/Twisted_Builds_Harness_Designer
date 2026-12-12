// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "calc/WireLength.h"

#include <QListWidget>
#include <QStringList>

namespace tbh::app {

class Document;

// Lists calc::findProblems() for the open harness, refreshed after every change: errors
// first, then warnings, then checks waiting on data. Segments without a length are one line
// when there are several (activating it selects them all).
class ProblemsPanel : public QListWidget
{
    Q_OBJECT

public:
    explicit ProblemsPanel(Document *document, QWidget *parent = nullptr);

signals:
    // Number of problems (not lines), and how many of each severity.
    void countChanged(int count);
    void summaryChanged(int errors, int warnings, int incomplete);
    void problemActivated(tbh::calc::Problem::Kind kind, const QStringList &itemIds);

private:
    void scheduleRefresh();
    void refresh();

    Document *m_document;
    bool m_pending = false;
};

} // namespace tbh::app
