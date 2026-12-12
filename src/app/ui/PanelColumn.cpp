// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/PanelColumn.h"
#include "ui/SideStrip.h"

#include <QAction>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <utility>

namespace tbh::app {

namespace {

// A panel opened in its own window; closing the window sends the panel back.
class PanelWindow : public QWidget
{
public:
    PanelWindow(const QString &title, std::function<void()> onClose, QWidget *parent)
        : QWidget(parent, Qt::Tool)
        , m_onClose(std::move(onClose))
    {
        setWindowTitle(title);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
    }

protected:
    void closeEvent(QCloseEvent *event) override
    {
        event->accept();
        if (m_onClose)
            std::exchange(m_onClose, nullptr)();
    }

private:
    std::function<void()> m_onClose;
};

// Restores `widget`'s share of its parent splitter to `extent` (or folds it to its minimum).
void setSplitterExtent(QWidget *widget, int extent)
{
    auto *splitter = qobject_cast<QSplitter *>(widget->parentWidget());
    if (!splitter)
        return;
    QList<int> sizes = splitter->sizes();
    const int index = splitter->indexOf(widget);
    if (index < 0 || sizes.size() < 2)
        return;
    int total = 0;
    for (int s : sizes)
        total += s;
    const int others = int(sizes.size()) - 1;
    const int rest = std::max(0, total - extent);
    for (int i = 0; i < sizes.size(); ++i)
        sizes[i] = i == index ? extent : rest / others;
    splitter->setSizes(sizes);
}

int splitterExtent(QWidget *widget)
{
    auto *splitter = qobject_cast<QSplitter *>(widget->parentWidget());
    if (!splitter)
        return -1;
    const int index = splitter->indexOf(widget);
    return index < 0 ? -1 : splitter->sizes().value(index, -1);
}

class ClickHandle : public QSplitterHandle
{
public:
    ClickHandle(Qt::Orientation orientation, PanelSplitter *parent)
        : QSplitterHandle(orientation, parent)
        , m_splitter(parent)
    {
        setToolTip(QSplitter::tr("Drag to resize; click to fold or open the panels"));
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        m_pressAt = event->globalPosition().toPoint();
        m_dragged = false;
        QSplitterHandle::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if ((event->globalPosition().toPoint() - m_pressAt).manhattanLength() > 3)
            m_dragged = true;
        QSplitterHandle::mouseMoveEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QSplitterHandle::mouseReleaseEvent(event);
        if (event->button() == Qt::LeftButton && !m_dragged)
            emit m_splitter->handleClicked(m_splitter->indexOf(this));
    }

private:
    PanelSplitter *m_splitter;
    QPoint m_pressAt;
    bool m_dragged = false;
};

} // namespace

QSplitterHandle *PanelSplitter::createHandle()
{
    return new ClickHandle(orientation(), this);
}

// ---- PanelColumn --------------------------------------------------------------

PanelColumn::PanelColumn(QWidget *parent)
    : QWidget(parent)
    , m_tabs(new QTabWidget(this))
    , m_openArea(new PanelSplitter(Qt::Vertical, this))
    , m_strip(new QWidget(this))
    , m_stripLayout(new QVBoxLayout(m_strip))
    , m_fold(new QToolButton(this))
    , m_menuButton(new QToolButton(this))
    , m_menuPopup(new QMenu(this))
{
    m_tabs->setDocumentMode(true);
    m_tabs->setTabPosition(QTabWidget::North);
    m_tabs->tabBar()->setExpanding(false);

    m_menuButton->setObjectName(QStringLiteral("panelMenu"));
    m_menuButton->setAutoRaise(true);
    m_menuButton->setText(QStringLiteral("≡")); // ≡
    m_menuButton->setPopupMode(QToolButton::InstantPopup);
    m_menuButton->setMenu(m_menuPopup);
    m_menuButton->setToolTip(tr("Panel menu"));
    m_menuButton->setAccessibleName(tr("Panel menu"));
    connect(m_menuPopup, &QMenu::aboutToShow, this, &PanelColumn::fillMenu);
    m_fold->setObjectName(QStringLiteral("panelFold"));
    m_fold->setAutoRaise(true);
    m_fold->setArrowType(Qt::RightArrow);
    m_fold->setToolTip(tr("Fold the panels to a strip (F12)"));
    m_fold->setAccessibleName(tr("Fold the panels"));
    connect(m_fold, &QToolButton::clicked, this, [this] { setFolded(true); });
    auto *corner = new QWidget(this);
    auto *cornerLayout = new QHBoxLayout(corner);
    cornerLayout->setContentsMargins(0, 0, 2, 0);
    cornerLayout->setSpacing(0);
    cornerLayout->addWidget(m_menuButton);
    cornerLayout->addWidget(m_fold);
    m_tabs->setCornerWidget(corner, Qt::TopRightCorner);

    m_strip->setObjectName(QStringLiteral("panelStrip"));
    m_stripLayout->setContentsMargins(0, 0, 0, 0);
    m_stripLayout->setSpacing(1);
    m_stripLayout->addStretch(1);
    m_strip->hide();

    m_openArea->setObjectName(QStringLiteral("panelOpenArea"));
    m_openArea->setChildrenCollapsible(false);
    m_openArea->addWidget(m_tabs);
    m_openArea->setStretchFactor(0, 1);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_strip);
    layout->addWidget(m_openArea, 1);
}

void PanelColumn::setBottomPanel(FoldablePanel *panel)
{
    m_bottom = panel;
    m_openArea->addWidget(panel);
    m_openArea->setStretchFactor(1, 0);
    m_openArea->setSizes({600, panel->openHeight()});
    connect(m_openArea, &PanelSplitter::handleClicked, panel, [panel] { panel->setFolded(!panel->isFolded()); });
    m_bottomStrip = new SideStrip(Qt::RightEdge, m_strip);
    m_bottomStrip->setText(panel->title());
    m_bottomStrip->setToolTip(tr("Open the panels on %1").arg(panel->title()));
    m_stripLayout->insertWidget(m_stripLayout->count() - 1, m_bottomStrip);
    connect(m_bottomStrip, &QAbstractButton::clicked, this, [this] {
        setFolded(false);
        m_bottom->toggleAction()->setChecked(true);
        m_bottom->setFolded(false);
    });
    connect(panel->toggleAction(), &QAction::toggled, this, [this] {
        syncStrips();
        syncVisible();
    });
    syncStrips();
}

void PanelColumn::setPanelLabel(QWidget *panel, const QString &label, const QIcon &icon)
{
    Panel *p = find(panel);
    if (!p)
        return;
    p->label = label;
    p->strip->setText(label);
    if (const int index = m_tabs->indexOf(panel); index >= 0) {
        m_tabs->setTabText(index, label);
        m_tabs->setTabIcon(index, icon);
    }
    p->strip->setIcon(icon);
}

PanelColumn::Panel *PanelColumn::find(QWidget *widget)
{
    for (Panel &p : m_panels) {
        if (p.widget == widget)
            return &p;
    }
    return nullptr;
}

const PanelColumn::Panel *PanelColumn::find(QWidget *widget) const
{
    return const_cast<PanelColumn *>(this)->find(widget);
}

void PanelColumn::addPanel(QWidget *panel, const QString &title)
{
    Panel p;
    p.widget = panel;
    p.title = title;
    p.strip = new SideStrip(Qt::RightEdge, m_strip);
    p.strip->setText(title);
    p.strip->setToolTip(tr("Open the panels on %1").arg(title));
    m_stripLayout->insertWidget(m_stripLayout->count() - 1, p.strip);
    connect(p.strip, &QAbstractButton::clicked, this, [this, panel] { showPanel(panel); });
    p.toggle = new QAction(title, this);
    p.toggle->setCheckable(true);
    p.toggle->setChecked(true);
    connect(p.toggle, &QAction::toggled, this, [this, panel](bool on) {
        if (Panel *found = find(panel))
            setPanelVisible(*found, on);
    });
    m_panels.push_back(p);
    dock(m_panels.back());
    syncStrips();
}

void PanelColumn::dock(Panel &panel)
{
    if (m_tabs->indexOf(panel.widget) >= 0)
        return;
    int index = 0;
    for (const Panel &p : m_panels) {
        if (p.widget == panel.widget)
            break;
        if (m_tabs->indexOf(p.widget) >= 0)
            ++index;
    }
    m_tabs->insertTab(index, panel.widget, panel.label.isEmpty() ? panel.title : panel.label);
}

void PanelColumn::undock(Panel &panel)
{
    if (const int index = m_tabs->indexOf(panel.widget); index >= 0)
        m_tabs->removeTab(index);
}

void PanelColumn::setPanelVisible(Panel &panel, bool visible)
{
    if (!visible) {
        if (panel.window) {
            QWidget *window = std::exchange(panel.window, nullptr);
            panel.widget->setParent(this);
            panel.widget->hide();
            window->deleteLater();
        }
        undock(panel);
        panel.widget->hide();
    } else if (!panel.window) {
        dock(panel);
    }
    if (panel.toggle->isChecked() != visible) {
        const QSignalBlocker blocker(panel.toggle);
        panel.toggle->setChecked(visible);
    }
    syncStrips();
    syncVisible();
}

void PanelColumn::syncStrips()
{
    for (const Panel &p : m_panels)
        p.strip->setVisible(m_tabs->indexOf(p.widget) >= 0);
    if (m_bottomStrip)
        m_bottomStrip->setVisible(m_bottom->toggleAction()->isChecked());
}

void PanelColumn::syncVisible()
{
    const bool bottom = m_bottom && m_bottom->toggleAction()->isChecked();
    m_tabs->setVisible(m_tabs->count() > 0);
    setVisible(m_tabs->count() > 0 || bottom);
}

void PanelColumn::setFolded(bool folded)
{
    if (folded == m_folded)
        return;
    if (folded) {
        if (const int extent = splitterExtent(this); extent > SideStrip::kWidth)
            m_openWidth = extent;
        m_folded = true;
        m_openArea->hide();
        m_strip->show();
        setFixedWidth(SideStrip::kWidth);
        setSplitterExtent(this, SideStrip::kWidth); // the canvases take the rest
    } else {
        m_folded = false;
        setMinimumWidth(0);
        setMaximumWidth(QWIDGETSIZE_MAX);
        m_strip->hide();
        m_openArea->show();
        setSplitterExtent(this, m_openWidth);
    }
    emit foldedChanged(m_folded);
}

void PanelColumn::showPanel(QWidget *panel)
{
    Panel *p = find(panel);
    if (!p)
        return;
    if (!p->toggle->isChecked())
        p->toggle->setChecked(true);
    if (p->window) {
        p->window->raise();
        p->window->activateWindow();
        return;
    }
    setFolded(false);
    m_tabs->setCurrentWidget(panel);
}

QWidget *PanelColumn::currentPanel() const
{
    return m_tabs->currentWidget();
}

QAction *PanelColumn::toggleAction(QWidget *panel) const
{
    const Panel *p = find(panel);
    return p ? p->toggle : nullptr;
}

bool PanelColumn::isInWindow(QWidget *panel) const
{
    const Panel *p = find(panel);
    return p && p->window;
}

void PanelColumn::openInWindow(QWidget *panel)
{
    Panel *p = find(panel);
    if (!p || p->window)
        return;
    const QSize size = panel->size().expandedTo(QSize(320, 400));
    undock(*p);
    auto *frame = new PanelWindow(
        p->title,
        [this, panel] {
            Panel *found = find(panel);
            if (!found || !found->window)
                return;
            QWidget *w = std::exchange(found->window, nullptr);
            panel->setParent(this);
            dock(*found);
            syncStrips();
            syncVisible();
            w->deleteLater();
        },
        window());
    frame->layout()->addWidget(panel);
    panel->show();
    frame->resize(size);
    p->window = frame;
    frame->show();
    syncStrips();
    syncVisible();
}

void PanelColumn::fillMenu()
{
    m_menuPopup->clear();
    QAction *fold = m_menuPopup->addAction(tr("Fold Panels"), this, [this] { setFolded(true); });
    fold->setShortcut(QKeySequence(Qt::Key_F12));
    fold->setShortcutVisibleInContextMenu(true);
    if (QWidget *current = currentPanel()) {
        const Panel *p = find(current);
        const QString title = p ? p->title : m_tabs->tabText(m_tabs->indexOf(current));
        m_menuPopup->addAction(tr("Open %1 in Its Own Window").arg(title), this,
                               [this, current] { openInWindow(current); });
        m_menuPopup->addAction(tr("Hide %1").arg(title), this, [this, current] {
            if (Panel *p = find(current))
                p->toggle->setChecked(false);
        });
    }
    m_menuPopup->addSeparator();
    for (const Panel &p : m_panels)
        m_menuPopup->addAction(p.toggle);
    if (m_bottom)
        m_menuPopup->addAction(m_bottom->toggleAction());
}

// ---- FoldablePanel ------------------------------------------------------------

FoldablePanel::FoldablePanel(QWidget *content, const QString &title, QWidget *parent)
    : QWidget(parent)
    , m_content(content)
    , m_fold(new QToolButton(this))
    , m_title(new QLabel(title, this))
    , m_toggle(new QAction(title, this))
{
    m_fold->setAutoRaise(true);
    m_fold->setArrowType(Qt::DownArrow);
    m_fold->setToolTip(tr("Fold to this header (F12 folds every panel)"));
    m_fold->setAccessibleName(tr("Fold %1").arg(title));
    connect(m_fold, &QToolButton::clicked, this, [this] { setFolded(!m_folded); });
    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("foldableHeader"));
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(2, 0, 4, 0);
    headerLayout->setSpacing(4);
    headerLayout->addWidget(m_fold);
    headerLayout->addWidget(m_title, 1);
    // A long title (the latest status message) is cut at the panel's edge, not widening it.
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_title->setMinimumWidth(1);
    header->setFixedHeight(m_fold->sizeHint().height());
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(header);
    layout->addWidget(content, 1);

    m_toggle->setCheckable(true);
    m_toggle->setChecked(true);
    connect(m_toggle, &QAction::toggled, this, &QWidget::setVisible);
}

void FoldablePanel::setTitle(const QString &title)
{
    m_title->setText(title);
    m_title->setToolTip(title);
}

QString FoldablePanel::title() const
{
    return m_title->text();
}

void FoldablePanel::setFolded(bool folded)
{
    if (folded == m_folded)
        return;
    const int header = m_fold->sizeHint().height();
    if (folded) {
        if (const int extent = splitterExtent(this); extent > header)
            m_openHeight = extent;
        m_folded = true;
        m_content->hide();
        setFixedHeight(header);
        setSplitterExtent(this, header); // the canvases take the rest
        m_fold->setArrowType(Qt::RightArrow);
        m_fold->setToolTip(tr("Open (F12 opens every panel)"));
    } else {
        m_folded = false;
        setMinimumHeight(0);
        setMaximumHeight(QWIDGETSIZE_MAX);
        m_content->show();
        setSplitterExtent(this, m_openHeight);
        m_fold->setArrowType(Qt::DownArrow);
        m_fold->setToolTip(tr("Fold to this header (F12 folds every panel)"));
    }
    emit foldedChanged(m_folded);
}

} // namespace tbh::app
