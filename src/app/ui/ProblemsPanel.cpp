// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ProblemsPanel.h"

#include "Document.h"
#include "commands/EntityCommands.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QStringList>
#include <QStyle>
#include <QTimer>
#include <QUndoStack>

#include <algorithm>
#include <memory>

namespace tbh::app {

ProblemsPanel::ProblemsPanel(Document *document, QWidget *parent)
    : QListWidget(parent)
    , m_document(document)
{
    setWordWrap(true);
    HarnessModel *model = document->model();
    connect(model, &HarnessModel::harnessReset, this, &ProblemsPanel::scheduleRefresh);
    connect(model, &HarnessModel::entityAdded, this, &ProblemsPanel::scheduleRefresh);
    connect(model, &HarnessModel::entityChanged, this, &ProblemsPanel::scheduleRefresh);
    connect(model, &HarnessModel::entityRemoved, this, &ProblemsPanel::scheduleRefresh);
    connect(model, &HarnessModel::settingsChanged, this, &ProblemsPanel::scheduleRefresh);
    connect(model, &HarnessModel::libraryChanged, this, &ProblemsPanel::scheduleRefresh);
    auto activate = [this](QListWidgetItem *item) {
        emit problemActivated(calc::Problem::Kind(item->data(Qt::UserRole).toInt()),
                              item->data(Qt::UserRole + 1).toStringList());
    };
    connect(this, &QListWidget::itemClicked, this, activate);
    connect(this, &QListWidget::itemActivated, this, activate);
    refresh();
}

void ProblemsPanel::setVehiclePackage(const vehicle::Package *package)
{
    m_package = package;
    scheduleRefresh();
}

void ProblemsPanel::scheduleRefresh()
{
    if (m_pending)
        return;
    m_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_pending = false;
        refresh();
    });
}

void ProblemsPanel::refresh()
{
    clear();
    using calc::Problem;
    std::vector<Problem> problems =
        calc::findProblems(m_document->model()->harness(), m_document->model()->library(), m_package);
    std::stable_sort(problems.begin(), problems.end(),
                     [](const Problem &a, const Problem &b) { return int(a.severity) < int(b.severity); });
    QStringList noLength, estimated;
    for (const Problem &p : problems) {
        if (p.kind == Problem::Kind::SegmentWithoutLength)
            noLength << p.itemId;
        else if (p.kind == Problem::Kind::VehicleEstimate)
            estimated << p.itemId;
    }
    auto iconFor = [this](Problem::Severity severity) {
        switch (severity) {
        case Problem::Severity::Error:
            return style()->standardIcon(QStyle::SP_MessageBoxCritical);
        case Problem::Severity::Warning:
            return style()->standardIcon(QStyle::SP_MessageBoxWarning);
        case Problem::Severity::Incomplete:
            break;
        }
        return style()->standardIcon(QStyle::SP_MessageBoxInformation);
    };
    int counts[3] = {0, 0, 0};
    bool lengthsListed = false, estimatesListed = false;
    for (const Problem &p : problems) {
        ++counts[int(p.severity)];
        QString text = p.message;
        QStringList ids{p.itemId};
        if (p.kind == Problem::Kind::SegmentWithoutLength && noLength.size() > 1) {
            if (lengthsListed)
                continue;
            lengthsListed = true;
            text = tr("%n layout segments have no length. Wire lengths, and the checks that need them, "
                      "wait on these.", nullptr, int(noLength.size()));
            ids = noLength;
        }
        if (p.kind == Problem::Kind::VehicleEstimate && estimated.size() > 1) {
            if (estimatesListed)
                continue;
            estimatesListed = true;
            text = tr("%n layout points and components are at first-estimate spots in the vehicle: place each "
                      "by hand, or confirm it (Arrange > Confirm Layout Points).", nullptr, int(estimated.size()));
            ids = estimated;
        }
        auto *item = new QListWidgetItem(iconFor(p.severity), text, this);
        item->setData(Qt::UserRole, int(p.kind));
        item->setData(Qt::UserRole + 1, ids);
        if (p.kind == Problem::Kind::CableSplit) {
            QStringList fix;
            for (const QString &id : calc::cableRouteFix(m_document->model()->harness(), p.itemId))
                fix << id;
            item->setData(Qt::UserRole + 2, fix);
            if (!fix.isEmpty())
                item->setToolTip(tr("Right-click to route the cable's wires together."));
        }
    }
    emit countChanged(int(problems.size()));
    emit summaryChanged(counts[0], counts[1], counts[2]);
}

QStringList ProblemsPanel::fixFor(int row) const
{
    const QListWidgetItem *it = item(row);
    return it ? it->data(Qt::UserRole + 2).toStringList() : QStringList();
}

bool ProblemsPanel::applyFix(int row)
{
    const QStringList ids = fixFor(row);
    if (ids.isEmpty())
        return false;
    HarnessModel *model = m_document->model();
    auto macro = std::make_unique<QUndoCommand>(tr("Route cable wires together"));
    for (const QString &id : ids) {
        const Wire *w = model->find<Wire>(id);
        if (!w)
            continue;
        Wire updated = *w;
        updated.routeSegmentIds.clear();
        new UpdateEntityCommand<Wire>(model, updated, {}, macro.get());
    }
    if (macro->childCount() == 0)
        return false;
    m_document->undoStack()->push(macro.release());
    return true;
}

void ProblemsPanel::contextMenuEvent(QContextMenuEvent *event)
{
    const QListWidgetItem *clicked = itemAt(event->pos());
    if (!clicked || calc::Problem::Kind(clicked->data(Qt::UserRole).toInt()) != calc::Problem::Kind::CableSplit)
        return;
    const int row = this->row(clicked);
    const QStringList ids = fixFor(row);
    QMenu menu(this);
    QAction *fix = ids.isEmpty()
                       ? menu.addAction(tr("No automatic fix: move the breakout or the splice in the layout"))
                       : menu.addAction(tr("Route the cable's wires together (clears %n manual route(s))", nullptr,
                                           int(ids.size())));
    fix->setEnabled(!ids.isEmpty());
    if (menu.exec(event->globalPos()) == fix)
        applyFix(row);
}

} // namespace tbh::app
