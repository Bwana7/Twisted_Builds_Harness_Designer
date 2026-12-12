// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ProblemsPanel.h"

#include "Document.h"

#include <QStyle>
#include <QStringList>

#include <algorithm>
#include <QTimer>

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
        calc::findProblems(m_document->model()->harness(), m_document->model()->library());
    std::stable_sort(problems.begin(), problems.end(),
                     [](const Problem &a, const Problem &b) { return int(a.severity) < int(b.severity); });
    QStringList noLength;
    for (const Problem &p : problems) {
        if (p.kind == Problem::Kind::SegmentWithoutLength)
            noLength << p.itemId;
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
    bool lengthsListed = false;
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
        auto *item = new QListWidgetItem(iconFor(p.severity), text, this);
        item->setData(Qt::UserRole, int(p.kind));
        item->setData(Qt::UserRole + 1, ids);
    }
    emit countChanged(int(problems.size()));
    emit summaryChanged(counts[0], counts[1], counts[2]);
}

} // namespace tbh::app
