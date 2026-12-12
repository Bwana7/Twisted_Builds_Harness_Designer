// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "calc/WireLength.h"

#include <QListWidget>
#include <QStringList>

namespace tbh::app {

class Document;

// Lists calc::findProblems() for the open harness, refreshed after every change: errors
// first, then warnings, then checks waiting on data. Segments without a length are one line
// when there are several (activating it selects them all). A cable split caused by manual
// routes can be fixed from the line's context menu (calc::cableRouteFix()).
class ProblemsPanel : public QListWidget
{
    Q_OBJECT

public:
    explicit ProblemsPanel(Document *document, QWidget *parent = nullptr);

    // The wires whose manual routes the line's fix clears (empty: no fix for that line).
    QStringList fixFor(int row) const;
    // Applies the line's fix as one undo step. False if it has none.
    bool applyFix(int row);
    // The harness's vehicle package, for routes through body panels; null = none. The
    // caller keeps it alive and sets it again when it changes.
    void setVehiclePackage(const vehicle::Package *package);

signals:
    // Number of problems (not lines), and how many of each severity.
    void countChanged(int count);
    void summaryChanged(int errors, int warnings, int incomplete);
    void problemActivated(tbh::calc::Problem::Kind kind, const QStringList &itemIds);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void scheduleRefresh();
    void refresh();

    Document *m_document;
    const vehicle::Package *m_package = nullptr;
    bool m_pending = false;
};

} // namespace tbh::app
