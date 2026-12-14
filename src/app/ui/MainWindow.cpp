// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.h"

#include "Document.h"
#include "io/FileFormat.h"
#include "Autosave.h"
#include "Highlighter.h"
#include "Preferences.h"
#include "ui/RecoveryDialog.h"
#include "bom/BomView.h"
#include "LibraryStore.h"
#include "SelectionModel.h"
#include "layout/LayoutScene.h"
#include "schematic/SchematicScene.h"
#include "ui/HelpDialog.h"
#include "commands/UndoBatch.h"
#include "ui/BulkheadDialog.h"
#include "ui/LibraryDialog.h"
#include "model/Queries.h"
#include "layout/LayoutView.h"
#include "vehicle/VehicleView.h"
#include "schematic/SchematicView.h"
#include "schematic/SheetTabBar.h"
#include "ui/Format.h"
#include "ui/PanelColumn.h"
#include "ui/ProblemsPanel.h"
#include "ui/StatusLog.h"
#include "ui/PreferencesDialog.h"
#include "print/PdfExport.h"
#include "ui/properties/ConnectorPanel.h"
#include "ui/properties/CablePanel.h"
#include "ui/properties/PropertiesPanel.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QInputDialog>
#include <QRegularExpression>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QVBoxLayout>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>

using namespace Qt::StringLiterals;

namespace tbh::app {

namespace {

constexpr auto kRecentFilesKey = "recentFiles";
constexpr auto kPanelsFoldedKey = "ui/panelsFolded";
constexpr auto kPanelsWidthKey = "ui/panelsWidth";
constexpr auto kPanelsTabKey = "ui/panelsTab";
constexpr auto kStatusFoldedKey = "ui/statusFolded";
constexpr auto kStatusHeightKey = "ui/statusHeight";
constexpr int kMaxRecentFiles = 10;
constexpr auto kSplitViewKey = "view/split";
constexpr auto kSplitStackedKey = "view/splitStacked";

QString fileFilter()
{
    return QCoreApplication::translate("tbh::app::MainWindow", "Harness files (*.%1)")
        .arg(io::kFileExtension);
}


} // namespace

MainWindow::MainWindow(Theme *theme, QWidget *parent)
    : QMainWindow(parent)
    , m_theme(theme)
    , m_document(new Document(this))
    , m_selection(new SelectionModel(m_document->model(), this))
{
    QString libraryWarning;
    m_document->model()->setUserLibrary(libraryStore::loadUserLibrary(&libraryWarning));
    if (!libraryWarning.isEmpty())
        QTimer::singleShot(0, this, [this, libraryWarning] {
            QMessageBox::warning(this, tr("Parts Library"), libraryWarning);
        });

    m_schematic = new SchematicView(m_document, m_selection, this);
    // The schematic editor page: sheet tabs over the canvas.
    m_schematicPage = new QWidget(this);
    auto *schematicLayout = new QVBoxLayout(m_schematicPage);
    schematicLayout->setContentsMargins(0, 0, 0, 0);
    schematicLayout->setSpacing(0);
    m_sheetTabs = new SheetTabBar(m_document, m_schematic->schematicScene(), m_schematicPage);
    schematicLayout->addWidget(m_sheetTabs);
    schematicLayout->addWidget(m_schematic, 1);
    m_layout = new LayoutEditor(m_document, m_selection, this);
    m_highlighter = new Highlighter(m_document->model(), m_selection, this);
    connect(m_highlighter, &Highlighter::changed, this, [this] {
        m_schematic->schematicScene()->setHighlight(m_highlighter->current());
        m_layout->view()->layoutScene()->setHighlight(m_highlighter->current());
    });
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(m_schematicPage, tr("Schematic"));
    m_tabs->addTab(m_layout, tr("Layout"));
    m_bom = new BomView(m_document, this);
    m_tabs->addTab(m_bom, tr("BOM"));
    connect(m_bom, &BomView::wireActivated, this, [this](const QString &wireId) {
        Selection selection;
        selection.wires.insert(wireId);
        m_selection->setSelection(selection);
        showEditor(m_schematic);
    });
    setCentralWidget(m_tabs);
    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->hide();
    m_lastCanvas = m_schematic;
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (now == m_schematic || m_schematicPage->isAncestorOf(now))
            m_lastCanvas = m_schematic;
        else if (m_layout->isAncestorOf(now))
            m_lastCanvas = m_layout->view();
    });

    createDocks();
    createMenus();

    connect(m_document, &Document::filePathChanged, this, &MainWindow::updateTitle);
    connect(m_document, &Document::modifiedChanged, this, &MainWindow::updateTitle);
    HarnessModel *model = m_document->model();
    connect(model, &HarnessModel::harnessReset, this, &MainWindow::refreshProjectTree);
    connect(model, &HarnessModel::infoChanged, this, &MainWindow::refreshProjectTree);
    connect(model, &HarnessModel::modulesChanged, this, &MainWindow::refreshProjectTree);
    connect(model, &HarnessModel::entityAdded, this, &MainWindow::refreshProjectTree);
    connect(model, &HarnessModel::entityRemoved, this, &MainWindow::refreshProjectTree);
    connect(model, &HarnessModel::entityChanged, this, [this](EntityKind kind) {
        if (kind != EntityKind::Wire)
            refreshProjectTree();
    });
    connect(m_schematic, &SchematicView::statusMessage, this, &MainWindow::postStatus);
    connect(m_layout->view(), &LayoutView::statusMessage, this, &MainWindow::postStatus);
    connect(m_layout->vehicleView(), &VehicleView::statusMessage, this, &MainWindow::postStatus);
    connect(m_layout->vehicleView(), &VehicleView::insertBulkheadRequested, this, &MainWindow::insertBulkheadAt);
    connect(m_selection, &SelectionModel::selectionChanged, this, &MainWindow::showSelectionStatus);

    m_autosave = new Autosave(m_document, this);
    m_autosave->setIntervalMinutes(preferences::autosaveMinutes());
    m_autosaveStatus = new QLabel(this);
    m_autosaveStatus->setObjectName(QStringLiteral("autosaveStatus"));
    statusBar()->addPermanentWidget(m_autosaveStatus);
    connect(m_autosave, &Autosave::saved, this, [this](const QDateTime &when) {
        m_autosaveStatus->setText(tr("Autosaved %1").arg(QLocale().toString(when.time(), QLocale::ShortFormat)));
        m_autosaveStatus->setToolTip(tr("Unsaved changes are kept in a recovery file. If the application "
                                        "closes unexpectedly, File > Recover Unsaved Work opens them."));
    });
    connect(m_autosave, &Autosave::saveFailed, this, [this](const QString &error) {
        m_autosaveStatus->setText(tr("Autosave failed"));
        m_autosaveStatus->setToolTip(error);
        postStatus(tr("Autosave failed: %1. Save your work.").arg(error));
    });
    // Saved, new or opened: nothing unsaved is protected by the recovery file any more.
    connect(m_document, &Document::modifiedChanged, this, [this](bool modified) {
        if (!modified)
            m_autosaveStatus->clear();
    });
    QTimer::singleShot(0, this, [this] { offerRecovery(true); });
    qApp->installEventFilter(this);

    refreshProjectTree();
    updateTitle();
    statusBar()->showMessage(tr("Ready"));
    resize(1400, 860);
}

bool MainWindow::layoutActive() const
{
    if (m_tabs->currentWidget() == m_splitter)
        return m_lastCanvas == m_layout->view();
    return m_tabs->currentWidget() == m_layout;
}

CanvasView *MainWindow::currentCanvas() const
{
    if (layoutActive())
        return m_layout->view();
    return m_schematic;
}

void MainWindow::showEditor(QWidget *editor)
{
    if (m_splitAction->isChecked()) {
        m_tabs->setCurrentWidget(m_splitter);
        CanvasView *canvas = editor == m_layout ? static_cast<CanvasView *>(m_layout->view()) : m_schematic;
        m_lastCanvas = canvas;
        canvas->setFocus();
    } else {
        m_tabs->setCurrentWidget(editor == m_schematic ? m_schematicPage : editor);
    }
}

void MainWindow::setSplitView(bool on)
{
    if (on == (m_tabs->indexOf(m_splitter) >= 0))
        return;
    const bool editorShown = m_tabs->currentWidget() != m_bom;
    // Taken before the tabs change: removing a tab moves the current index.
    QWidget *activeEditor = layoutActive() ? static_cast<QWidget *>(m_layout) : m_schematic;
    if (on) {
        m_tabs->removeTab(m_tabs->indexOf(m_schematicPage));
        m_tabs->removeTab(m_tabs->indexOf(m_layout));
        m_splitter->addWidget(m_schematicPage);
        m_splitter->addWidget(m_layout);
        // Resizing the window keeps the split proportional.
        m_splitter->setStretchFactor(0, 1);
        m_splitter->setStretchFactor(1, 1);
        // The tab stack hid them; the splitter does not show hidden children itself.
        m_schematicPage->show();
        m_layout->show();
        m_tabs->insertTab(0, m_splitter, tr("Schematic + Layout"));
        equalizeSplit();
    } else {
        m_tabs->removeTab(m_tabs->indexOf(m_splitter));
        m_tabs->insertTab(0, m_schematicPage, tr("Schematic"));
        m_tabs->insertTab(1, m_layout, tr("Layout"));
    }
    m_lastCanvas = activeEditor == m_layout ? static_cast<CanvasView *>(m_layout->view()) : m_schematic;
    if (editorShown)
        showEditor(activeEditor);
    syncToolbars();
}

void MainWindow::setSplitStacked(bool stacked)
{
    m_splitter->setOrientation(stacked ? Qt::Vertical : Qt::Horizontal);
    equalizeSplit();
}

void MainWindow::equalizeSplit()
{
    // Deferred: the splitter only has its real size once the tab is laid out; proportional
    // sizes set before that drift as the layout editor's size hint takes the extra space.
    QTimer::singleShot(0, m_splitter, [splitter = m_splitter] {
        const int total = splitter->orientation() == Qt::Horizontal ? splitter->width() : splitter->height();
        splitter->setSizes({total / 2, total - total / 2});
    });
}

void MainWindow::styleButtons()
{
    const QPalette palette = QApplication::palette();
    // Toolbar buttons: a neutral outline (between text and background, visible in both themes);
    // the active tool gets the accent color.
    QColor outline = palette.color(QPalette::ButtonText);
    outline.setAlphaF(0.35);
    const QString toolbar =
        QStringLiteral("QToolBar { spacing: 1px; padding: 0px 2px; }"
                       "QToolButton { border: 1px solid %1; border-radius: 3px; padding: 1px 6px; margin: 1px 1px; }"
                       "QToolButton:hover { background: %2; }"
                       "QToolButton:checked { background: %2; border-color: %3; }")
            .arg(outline.name(QColor::HexArgb), palette.color(QPalette::Button).name(),
                 palette.color(QPalette::Highlight).name());
    for (QToolBar *bar : {m_schematicBar, m_layoutBar})
        bar->setStyleSheet(toolbar);
    // Split view: outlined in the accent color, filled with it while split view is on.
    m_splitButton->setStyleSheet(
        QStringLiteral("QToolButton { color: %1; border: 1px solid %2; border-radius: 4px; padding: 2px 10px;"
                       " margin: 2px; }"
                       "QToolButton:hover { background: %3; }"
                       "QToolButton:checked { background: %2; color: %4; }")
            .arg(palette.color(QPalette::ButtonText).name(), palette.color(QPalette::Highlight).name(),
                 palette.color(QPalette::Button).name(), palette.color(QPalette::HighlightedText).name()));
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_layoutBar) // built last
        styleButtons();
}

void MainWindow::syncToolbars()
{
    // Split view shows both editors, so it shows both toolbars.
    const bool split = m_tabs->currentWidget() == m_splitter;
    m_schematicBar->setVisible(split || !layoutActive());
    m_layoutBar->setVisible(split || layoutActive());
}

void MainWindow::createDocks()
{
    // Inkscape-style: the panels in one column right of the canvases, as tabs (Project,
    // Properties, Problems), with Status under them; the column folds to a strip (its arrow,
    // a click on the line beside it, or F12) and Status to its header.
    m_projectTree = new QTreeWidget(this);
    m_projectTree->setHeaderHidden(true);
    m_projectTree->setAccessibleName(tr("Project contents"));
    m_projectTree->setToolTip(tr("Click a group or an item to select it and show it in the schematic and layout"));
    connect(m_projectTree, &QTreeWidget::itemClicked, this, &MainWindow::locateProjectItem);
    connect(m_projectTree, &QTreeWidget::itemActivated, this, &MainWindow::locateProjectItem);

    auto *properties = new PropertiesPanel(m_document, m_selection, this);
    connect(properties->connectorPanel(), &ConnectorPanel::displayChangeRequested, m_schematic,
            &SchematicView::setConnectorDisplay);
    connect(properties->cablePanel(), &CablePanel::addShieldRequested, m_schematic, &SchematicView::addShieldWire);
    auto *scroll = new QScrollArea(this);
    scroll->setWidget(properties);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    m_propertiesPage = scroll;

    auto *problems = new ProblemsPanel(m_document, this);
    problems->setAccessibleName(tr("Problems"));
    problems->setVehiclePackage(m_layout->vehicleView()->package());
    connect(m_layout->vehicleView(), &VehicleView::packageChanged, problems, &ProblemsPanel::setVehiclePackage);
    m_problemsPage = problems;
    m_statusLog = new StatusLog(this);
    m_status = new FoldablePanel(m_statusLog, tr("Status"), this);
    m_status->setObjectName(QStringLiteral("statusPanel"));

    m_panels = new PanelColumn(this);
    m_panels->setObjectName(QStringLiteral("panelColumn"));
    m_panels->addPanel(m_projectTree, tr("Project"));
    m_panels->addPanel(scroll, tr("Properties"));
    m_panels->addPanel(problems, tr("Problems"));
    m_panels->setBottomPanel(m_status);
    m_panels->showPanel(scroll);

    QWidget *tabs = takeCentralWidget();
    m_canvasSplit = new PanelSplitter(Qt::Horizontal, this);
    m_canvasSplit->setObjectName(QStringLiteral("canvasPanelSplit"));
    m_canvasSplit->addWidget(tabs);
    m_canvasSplit->addWidget(m_panels);
    m_canvasSplit->setStretchFactor(0, 1);
    m_canvasSplit->setStretchFactor(1, 0);
    m_canvasSplit->setChildrenCollapsible(false);
    m_canvasSplit->setSizes({1040, 360});
    setCentralWidget(m_canvasSplit);
    connect(m_canvasSplit, &PanelSplitter::handleClicked, this, [this] { m_panels->setFolded(!m_panels->isFolded()); });
    restorePanelState();

    // The Problems tab reads e.g. "Problems (52)", with the worst kind's icon.
    connect(problems, &ProblemsPanel::summaryChanged, m_panels,
            [this](int errors, int warnings, int incomplete) {
                QStringList parts;
                if (errors)
                    parts << tr("%n error(s)", nullptr, errors);
                if (warnings)
                    parts << tr("%n warning(s)", nullptr, warnings);
                if (incomplete)
                    parts << tr("%n incomplete", nullptr, incomplete);
                const int total = errors + warnings + incomplete;
                const QStyle::StandardPixmap icon = errors     ? QStyle::SP_MessageBoxCritical
                                                    : warnings ? QStyle::SP_MessageBoxWarning
                                                               : QStyle::SP_MessageBoxInformation;
                m_panels->setPanelLabel(m_problemsPage, total ? tr("Problems (%1)").arg(total) : tr("Problems"),
                                        total ? style()->standardIcon(icon) : QIcon());
                m_problemsPage->setToolTip(parts.isEmpty() ? tr("No problems") : parts.join(u", "));
            });
    connect(problems, &ProblemsPanel::problemActivated, this,
            [this](calc::Problem::Kind kind, const QStringList &ids) {
                Selection selection;
                for (const QString &id : ids) {
                    if (kind == calc::Problem::Kind::PartMismatch) {
                        if (m_document->model()->find<Connector>(id))
                            selection.connectors.insert(id);
                        else
                            selection.freeEnds.insert(id);
                    } else if (kind == calc::Problem::Kind::MateMismatch) {
                        selection.connectors.insert(id);
                    } else if (kind == calc::Problem::Kind::UnknownModule) {
                        if (m_document->model()->find<Connector>(id))
                            selection.connectors.insert(id);
                        else if (m_document->model()->find<Splice>(id))
                            selection.splices.insert(id);
                        else
                            selection.freeEnds.insert(id);
                    } else if (kind == calc::Problem::Kind::UnroutedWire
                               || kind == calc::Problem::Kind::DuplicateCircuitId
                               || kind == calc::Problem::Kind::ModuleCrossing) {
                        selection.wires.insert(id);
                    } else if (kind == calc::Problem::Kind::CableSplit
                               || kind == calc::Problem::Kind::CableWithoutDiameter
                               || kind == calc::Problem::Kind::CableFanOut) {
                        selection.cables.insert(id);
                    } else if (kind == calc::Problem::Kind::ComponentClash
                               || kind == calc::Problem::Kind::ComponentConnector) {
                        selection.components.insert(id);
                    } else if (kind == calc::Problem::Kind::AutoPlaced) {
                        selection.layoutNodes.insert(id);
                    } else if (kind == calc::Problem::Kind::VehicleEstimate) {
                        if (m_document->model()->find<LayoutNode>(id))
                            selection.layoutNodes.insert(id);
                        else
                            selection.components.insert(id);
                    } else {
                        selection.layoutSegments.insert(id);
                    }
                }
                const bool inVehicle = kind == calc::Problem::Kind::PanelCrossing
                                       || kind == calc::Problem::Kind::SupportSpacing
                                       || kind == calc::Problem::Kind::VehicleEstimate
                                       || kind == calc::Problem::Kind::ComponentClash
                                       || kind == calc::Problem::Kind::ComponentConnector;
                const bool inLayout = inVehicle || kind == calc::Problem::Kind::SegmentWithoutLength
                                      || kind == calc::Problem::Kind::AutoPlaced
                                      || kind == calc::Problem::Kind::SleevingTooSmall;
                showEditor(inLayout ? static_cast<QWidget *>(m_layout) : static_cast<QWidget *>(m_schematic));
                if (inVehicle)
                    m_layout->showVehicle(true);
                m_selection->setSelection(selection);
            });
}

void MainWindow::createMenus()
{
    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&New"), QKeySequence::New, this, &MainWindow::newFile);
    file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openWithDialog);
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    rebuildRecentMenu();
    file->addSeparator();
    file->addAction(tr("&Save"), QKeySequence::Save, this, &MainWindow::save);
    file->addAction(tr("Save &As..."), QKeySequence::SaveAs, this, &MainWindow::saveAs);
    file->addSeparator();
    file->addAction(tr("&Export BOM (CSV)..."), this, [this] { m_bom->exportCsv(); });
    file->addAction(tr("Export Build Package (&PDF)..."), this, &MainWindow::exportPdf);
    file->addAction(tr("Recover &Unsaved Work..."), this, [this] { offerRecovery(false); });
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence(Qt::CTRL | Qt::Key_Q), this, &QWidget::close);

    SchematicView *view = m_schematic;
    LayoutView *layout = m_layout->view();
    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    QAction *undo = m_document->undoStack()->createUndoAction(this, tr("&Undo"));
    undo->setShortcut(QKeySequence::Undo);
    QAction *redo = m_document->undoStack()->createRedoAction(this, tr("&Redo"));
    redo->setShortcut(QKeySequence::Redo);
    edit->addAction(undo);
    edit->addAction(redo);
    edit->addSeparator();
    // Canvas actions: shortcuts only fire while an editor canvas has focus, so they never
    // steal keys (Delete, Ctrl+C...) from text fields and tables in the panels. From the
    // menu they act on the editor of the current tab (in split view, the one last focused);
    // `onLayout` may be empty.
    auto canvasAction = [&](QMenu *menu, const QString &text, const QKeySequence &key,
                            std::function<void()> onSchematic, std::function<void()> onLayout) {
        QAction *action = menu->addAction(text);
        action->setShortcut(key);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(action);
        if (onLayout)
            layout->addAction(action);
        connect(action, &QAction::triggered, this, [this, onSchematic, onLayout] {
            if (!layoutActive())
                onSchematic();
            else if (onLayout)
                onLayout();
        });
        return action;
    };
    canvasAction(edit, tr("&Copy"), QKeySequence::Copy, [view] { view->copySelection(); }, {});
    canvasAction(edit, tr("&Paste"), QKeySequence::Paste, [view] { view->paste(); }, {});
    canvasAction(edit, tr("D&uplicate"), QKeySequence(Qt::CTRL | Qt::Key_D), [view] { view->duplicateSelection(); },
                 {});
    QAction *del = canvasAction(edit, tr("&Delete"), QKeySequence::Delete, [view] { view->deleteSelection(); },
                                [layout] { layout->deleteSelection(); });
    del->setShortcuts({QKeySequence::Delete, QKeySequence(Qt::Key_Backspace)});
    canvasAction(edit, tr("Re&name"), QKeySequence(Qt::Key_F2), [view] { view->renameSelection(); }, {});
    canvasAction(edit, tr("Select &All"), QKeySequence::SelectAll, [view] { view->selectAll(); },
                 [layout] { layout->selectAll(); });
    edit->addSeparator();
    edit->addAction(tr("&Find Pin..."), QKeySequence::Find, this, [this] {
        showEditor(m_schematic);
        m_find->setFocus();
        m_find->selectAll();
    });
    edit->addSeparator();
    edit->addAction(tr("Parts &Library..."), this, &MainWindow::editLibrary);
    QAction *preferences = edit->addAction(tr("&Preferences..."), QKeySequence(Qt::CTRL | Qt::Key_Comma), this,
                                           [this] {
                                               if (PreferencesDialog(this).exec() == QDialog::Accepted)
                                                   m_autosave->setIntervalMinutes(preferences::autosaveMinutes());
                                           });
    preferences->setMenuRole(QAction::PreferencesRole);

    // Tools of one editor: shortcuts bound to that editor only, so both can use V/W.
    auto toolAction = [this](QWidget *owner, QActionGroup *group, const QString &text, const QKeySequence &key,
                             const QString &tip, std::function<void()> slot) {
        QAction *action = new QAction(text, this);
        action->setShortcut(key);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        action->setToolTip(tip);
        if (group) {
            action->setCheckable(true);
            group->addAction(action);
        }
        owner->addAction(action);
        connect(action, &QAction::triggered, this, slot);
        return action;
    };

    QMenu *place = menuBar()->addMenu(tr("&Place"));
    auto *schematicTools = new QActionGroup(this);
    QAction *selectTool = toolAction(view, schematicTools, tr("Select"), QKeySequence(Qt::Key_V),
                                     tr("Select and move items; drag from a pin to draw a wire, or "
                                        "drag a selected wire's end to re-attach it (V)"),
                                     [view] { view->setTool(SchematicView::Tool::Select); });
    QAction *wireTool = toolAction(view, schematicTools, tr("Wire"), QKeySequence(Qt::Key_W),
                                   tr("Draw wires from pins, splices, flying leads or eyelets (W)"),
                                   [view] { view->setTool(SchematicView::Tool::Wire); });
    selectTool->setChecked(true);
    QAction *addConnector = toolAction(view, nullptr, tr("Add Connector"), QKeySequence(Qt::Key_C),
                                       tr("Add a connector (C)"), [view] { view->addConnector(); });
    QAction *addSplice = toolAction(view, nullptr, tr("Add Splice"), QKeySequence(Qt::Key_S),
                                    tr("Add a splice (S)"), [view] { view->addSplice(); });
    QAction *addFlyingLead = toolAction(view, nullptr, tr("Add Flying Lead"), QKeySequence(Qt::Key_F),
                                        tr("Add a flying lead; drag from its lead to wire it (F)"),
                                        [view] { view->addFreeEnd(FreeEndKind::FlyingLead); });
    QAction *addEyelet = toolAction(view, nullptr, tr("Add Eyelet"), QKeySequence(Qt::Key_E),
                                    tr("Add an eyelet; drag from its lead to wire it (E)"),
                                    [view] { view->addFreeEnd(FreeEndKind::Eyelet); });
    QAction *addGround = toolAction(view, nullptr, tr("Add Ground"), QKeySequence(Qt::Key_G),
                                    tr("Add a ground eyelet drawn with the ground symbol; set the symbol of "
                                       "any splice or free end in its properties (G)"),
                                    [view] { view->addFreeEnd(FreeEndKind::Eyelet, SchematicSymbol::Ground,
                                                              QStringLiteral("GND")); });
    auto *layoutTools = new QActionGroup(this);
    QAction *layoutSelect = toolAction(layout, layoutTools, tr("Select"), QKeySequence(Qt::Key_V),
                                       tr("Select and move layout points; double-click a segment to "
                                          "type its length (V)"),
                                       [layout] { layout->setTool(LayoutView::Tool::Select); });
    QAction *segmentTool = toolAction(layout, layoutTools, tr("Segment"), QKeySequence(Qt::Key_W),
                                      tr("Drag from a point to another point, or to empty space, to add "
                                         "a segment (W)"),
                                      [layout] { layout->setTool(LayoutView::Tool::Segment); });
    layoutSelect->setChecked(true);
    QAction *addBranch = toolAction(layout, nullptr, tr("Add Branch Point"), QKeySequence(Qt::Key_B),
                                    tr("Add a branch point (B)"), [layout] { layout->addBranchPoint(); });
    place->addSection(tr("Schematic"));
    QAction *addSchematicNote = toolAction(view, nullptr, tr("Add Note"), QKeySequence(Qt::Key_N),
                                           tr("Add a text note to the schematic (N)"), [view] { view->addNote(); });
    QAction *addOutline = toolAction(view, nullptr, tr("Add Outline"), QKeySequence(Qt::Key_O),
                                     tr("Draw a dashed outline around the selected items, e.g. the connectors "
                                        "of one assembly; dragging its edge moves everything inside (O)"),
                                     [view] { view->addOutline(); });
    place->addActions({addConnector, addSplice, addFlyingLead, addEyelet, addGround, addSchematicNote, addOutline,
                       selectTool, wireTool});
    QMenu *existing = place->addMenu(tr("Add E&xisting Item to Sheet"));
    existing->setToolTip(tr("Show a connector, splice or free end from another sheet on this one: the same item, not a copy"));
    connect(existing, &QMenu::aboutToShow, view, [view, existing] {
        existing->clear();
        view->addExistingItemActions(existing);
    });
    place->addSection(tr("Layout"));
    QAction *addNote = toolAction(layout, nullptr, tr("Add Note"), QKeySequence(Qt::Key_N),
                                  tr("Add a text note to the layout (N)"), [layout] { layout->addNote(); });
    place->addActions({addBranch, addNote, layoutSelect, segmentTool});

    QMenu *arrange = menuBar()->addMenu(tr("&Arrange"));
    const std::pair<QString, Qt::Alignment> alignments[] = {
        {tr("Align &Left"), Qt::AlignLeft},       {tr("Align &Right"), Qt::AlignRight},
        {tr("Align &Top"), Qt::AlignTop},         {tr("Align &Bottom"), Qt::AlignBottom},
        {tr("Align Centers &Horizontally"), Qt::AlignHCenter},
        {tr("Align Centers &Vertically"), Qt::AlignVCenter}};
    for (const auto &[text, alignment] : alignments)
        arrange->addAction(text, view, [view, alignment] { view->align(alignment); });
    arrange->addSeparator();
    arrange->addAction(tr("Distribute Hori&zontally"), view, [view] { view->distribute(Qt::Horizontal); });
    arrange->addAction(tr("Distribute Verti&cally"), view, [view] { view->distribute(Qt::Vertical); });
    arrange->addSeparator();
    QAction *untangle = arrange->addAction(tr("&Untangle Wire Runs"), view, [view] { view->untangleWireRuns(); });
    untangle->setStatusTip(tr("Move wire runs clear of other items and of each other (the selected wires, "
                              "or all on this sheet)"));
    arrange->addSeparator();
    m_insertBulkhead = arrange->addAction(tr("Insert &Bulkhead..."), this, &MainWindow::insertBulkhead);
    m_insertBulkhead->setObjectName(u"insertBulkheadAction"_s);
    m_insertBulkhead->setStatusTip(tr("Carry the wires of the selected layout segment through a panel on a mated "
                                      "connector pair, splitting the harness into two modules"));
    auto updateBulkhead = [this] {
        const Selection &s = m_selection->selection();
        m_insertBulkhead->setEnabled(s.layoutSegments.size() == 1);
    };
    connect(m_selection, &SelectionModel::selectionChanged, this, updateBulkhead);
    updateBulkhead();
    QAction *attach = arrange->addAction(tr("&Join Wired Items to the Layout"), this, [this] {
        QStringList notes;
        auto command = app::attachWiredItems(m_document->model(), &notes);
        if (command)
            m_document->undoStack()->push(command.release());
        postStatus(notes.isEmpty() ? tr("Every wired item that can join a loom is in the layout.") : notes.join(u' '));
    });
    attach->setStatusTip(tr("Put each item that has wires but no layout point beside the loom of the item it shares "
                            "the most wires with; each stays flagged in Problems until moved or confirmed"));
    QAction *confirm = arrange->addAction(tr("Con&firm Layout Points"), this, [this] {
        const Selection &selected = m_selection->selection();
        auto command = app::confirmLayoutPoints(m_document->model(), selected.layoutNodes, selected.components);
        if (command)
            m_document->undoStack()->push(command.release());
        const bool chose = !selected.layoutNodes.isEmpty() || !selected.components.isEmpty();
        postStatus(command ? tr("Confirmed.") : tr("Nothing flagged %1.").arg(chose ? tr("is selected") : tr("is left")));
    });
    confirm->setStatusTip(tr("Accept where the app put the selected layout points and components, in the layout "
                             "and in the vehicle (else everything it placed)"));
    QAction *moduleSheets = arrange->addAction(tr("Sheets from &Modules"), this, &MainWindow::syncModuleSheets);
    moduleSheets->setObjectName(u"moduleSheetsAction"_s);
    moduleSheets->setStatusTip(tr("Give each section between bulkheads a module, and each module a sheet showing "
                                  "its items, its wires and both halves of its bulkheads"));
    arrange->addSeparator();
    QMenu *moveToSheet = arrange->addMenu(tr("Move to &Sheet"));
    connect(moveToSheet, &QMenu::aboutToShow, view, [view, moveToSheet] {
        moveToSheet->clear();
        view->addMoveToSheetActions(moveToSheet);
    });
    QMenu *showOnSheet = arrange->addMenu(tr("Also Show on Sh&eet"));
    connect(showOnSheet, &QMenu::aboutToShow, view, [view, showOnSheet] {
        showOnSheet->clear();
        view->addShowOnSheetActions(showOnSheet);
    });

    m_viewMenu = menuBar()->addMenu(tr("&View"));
    m_viewMenu->addAction(tr("Zoom &In"), QKeySequence::ZoomIn, this, [this] { currentCanvas()->zoomIn(); });
    m_viewMenu->addAction(tr("Zoom &Out"), QKeySequence::ZoomOut, this, [this] { currentCanvas()->zoomOut(); });
    QAction *fit = m_viewMenu->addAction(tr("Zoom to &Fit"), QKeySequence(Qt::CTRL | Qt::Key_0), this,
                                         [this] { currentCanvas()->zoomToFit(); });
    QAction *snap = m_viewMenu->addAction(tr("&Snap to Grid"));
    snap->setCheckable(true);
    snap->setChecked(true);
    connect(snap, &QAction::toggled, this, [view, layout](bool on) {
        view->setSnapToGrid(on);
        layout->setSnapToGrid(on);
    });
    QAction *highlight = m_viewMenu->addAction(tr("&Highlight Related Items"));
    highlight->setCheckable(true);
    highlight->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
    highlight->setToolTip(tr("Selecting something highlights everything connected to it and dims the rest"));
    highlight->setChecked(QSettings().value(QStringLiteral("view/highlight"), true).toBool());
    m_highlighter->setEnabled(highlight->isChecked());
    connect(highlight, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/highlight"), on);
        m_highlighter->setEnabled(on);
    });
    QAction *diameters = m_viewMenu->addAction(tr("Show &Bundle Diameters"));
    diameters->setCheckable(true);
    diameters->setChecked(QSettings().value(QStringLiteral("view/bundleDiameters"), true).toBool());
    m_layout->view()->layoutScene()->setShowBundleDiameters(diameters->isChecked());
    connect(diameters, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/bundleDiameters"), on);
        m_layout->view()->layoutScene()->setShowBundleDiameters(on);
    });
    QAction *factory = m_viewMenu->addAction(tr("Show F&actory Harness"));
    factory->setCheckable(true);
    factory->setToolTip(tr("Draw the existing (factory) harness faded in the layout; off shows only the add-on"));
    factory->setChecked(QSettings().value(QStringLiteral("view/factoryHarness"), true).toBool());
    m_layout->view()->layoutScene()->setShowFactoryHarness(factory->isChecked());
    connect(factory, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/factoryHarness"), on);
        m_layout->view()->layoutScene()->setShowFactoryHarness(on);
    });
    m_viewMenu->addSeparator();
    m_splitAction = m_viewMenu->addAction(tr("S&plit Schematic and Layout"));
    m_splitAction->setCheckable(true);
    m_splitAction->setObjectName(QStringLiteral("splitViewAction"));
    m_splitAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    m_splitAction->setToolTip(tr("Show the schematic and the layout at the same time (Ctrl+\\)"));
    m_splitAction->setIconText(tr("Split View"));
    QMenu *splitDirection = m_viewMenu->addMenu(tr("Split &Direction"));
    auto *directionGroup = new QActionGroup(this);
    QAction *sideBySide = splitDirection->addAction(tr("&Side by Side"));
    QAction *stacked = splitDirection->addAction(tr("S&tacked"));
    stacked->setObjectName(QStringLiteral("splitStackedAction"));
    for (QAction *action : {sideBySide, stacked}) {
        action->setCheckable(true);
        directionGroup->addAction(action);
    }
    const bool stackedSaved = QSettings().value(QLatin1String(kSplitStackedKey), false).toBool();
    (stackedSaved ? stacked : sideBySide)->setChecked(true);
    setSplitStacked(stackedSaved);
    connect(stacked, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QLatin1String(kSplitStackedKey), on);
        setSplitStacked(on);
    });
    m_splitButton = new QToolButton(m_tabs);
    m_splitButton->setDefaultAction(m_splitAction);
    m_splitButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_tabs->setCornerWidget(m_splitButton, Qt::TopRightCorner);
    m_viewMenu->addSeparator();
    QAction *foldPanels = m_viewMenu->addAction(tr("&Fold Panels"), QKeySequence(Qt::Key_F12), this, [this] {
        // As Inkscape's F12: the panels out of the way, or back.
        m_panels->setFolded(!m_panels->isFolded());
    });
    foldPanels->setObjectName(QStringLiteral("foldPanelsAction"));
    foldPanels->setStatusTip(tr("Fold the panels to strips for the most canvas, or open them again"));
    m_viewMenu->addAction(m_panels->toggleAction(m_projectTree));
    m_viewMenu->addAction(m_panels->toggleAction(m_propertiesPage));
    m_viewMenu->addAction(m_panels->toggleAction(m_problemsPage));
    m_viewMenu->addAction(m_status->toggleAction());
    m_viewMenu->addSeparator();
    QMenu *themeMenu = m_viewMenu->addMenu(tr("&Theme"));
    auto *themeGroup = new QActionGroup(this);
    const std::pair<Theme::Mode, QString> modes[] = {{Theme::Mode::System, tr("&System")},
                                                     {Theme::Mode::Light, tr("&Light")},
                                                     {Theme::Mode::Dark, tr("&Dark")}};
    for (const auto &[mode, label] : modes) {
        QAction *action = themeMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(m_theme->mode() == mode);
        themeGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode] { m_theme->setMode(mode); });
    }

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&Getting Started"), QKeySequence::HelpContents, this,
                    [this] { showHelp(HelpDialog::Page::GettingStarted); });
    help->addAction(tr("&Keyboard Shortcuts"), QKeySequence(Qt::CTRL | Qt::Key_Slash), this,
                    [this] { showHelp(HelpDialog::Page::Shortcuts); });
    help->addAction(tr("&Mouse"), this, [this] { showHelp(HelpDialog::Page::Mouse); });
    help->addSeparator();
    help->addAction(tr("&About"), this, &MainWindow::showAbout);

    // One toolbar per editor; the current tab decides which is shown (both in split view).
    QToolBar *schematicBar = addToolBar(tr("Schematic"));
    schematicBar->setObjectName(QStringLiteral("schematicToolbar"));
    schematicBar->setMovable(false);
    schematicBar->addActions({selectTool, wireTool});
    schematicBar->addSeparator();
    // Short labels on the buttons ("Add:" says what they do); menus and the shortcut list
    // keep the full names.
    addConnector->setIconText(tr("Connector"));
    addSplice->setIconText(tr("Splice"));
    addFlyingLead->setIconText(tr("Flying Lead"));
    addEyelet->setIconText(tr("Eyelet"));
    addGround->setIconText(tr("Ground"));
    fit->setIconText(tr("Fit"));
    addBranch->setIconText(tr("Branch Point"));
    auto *addLabel = new QLabel(tr("Add:"), schematicBar);
    addLabel->setContentsMargins(4, 0, 2, 0);
    schematicBar->addWidget(addLabel);
    schematicBar->addActions({addConnector, addSplice, addFlyingLead, addEyelet, addGround});
    schematicBar->addSeparator();
    schematicBar->addAction(fit);
    schematicBar->addSeparator();
    m_find = new QLineEdit(schematicBar);
    m_find->setPlaceholderText(tr("Find pin or circuit (Enter = next)"));
    m_find->setClearButtonEnabled(true);
    m_find->setAccessibleName(tr("Find pin or circuit"));
    m_find->setMaximumWidth(220);
    schematicBar->addWidget(m_find);
    connect(m_find, &QLineEdit::returnPressed, view, [this] { m_schematic->find(m_find->text()); });
    connect(m_find, &QLineEdit::textChanged, view, [this](const QString &text) {
        if (text.isEmpty())
            m_schematic->find({});
    });

    QToolBar *layoutBar = addToolBar(tr("Layout"));
    layoutBar->setObjectName(QStringLiteral("layoutToolbar"));
    layoutBar->setMovable(false);
    layoutBar->addActions({layoutSelect, segmentTool});
    layoutBar->addSeparator();
    layoutBar->addWidget(new QLabel(tr("Add:"), layoutBar));
    layoutBar->addAction(addBranch);
    layoutBar->addSeparator();
    layoutBar->addAction(fit);

    for (QToolBar *bar : {schematicBar, layoutBar})
        bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_schematicBar = schematicBar;
    m_layoutBar = layoutBar;
    styleButtons();
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::syncToolbars);
    connect(m_splitAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QLatin1String(kSplitViewKey), on);
        setSplitView(on);
    });
    m_splitAction->setChecked(QSettings().value(QLatin1String(kSplitViewKey), false).toBool());
    syncToolbars();
}

void MainWindow::offerRecovery(bool quietIfNone)
{
    RecoveryDialog dialog(this);
    if (dialog.isEmpty()) {
        if (!quietIfNone)
            QMessageBox::information(this, tr("Recover Unsaved Work"), tr("There is no unsaved work to recover."));
        return;
    }
    if (dialog.exec() != QDialog::Accepted || !maybeSave())
        return;
    const RecoveryInfo info = dialog.chosen();
    QString error;
    if (!m_document->openRecovered(info.recoveryFile, info.originalPath, &error)) {
        QMessageBox::critical(this, tr("Recover Unsaved Work"), error);
        return;
    }
    // Keep the work safe under this session before dropping the old copy.
    if (m_autosave->saveNow(&error))
        Autosave::removeRecovery(info);
    postStatus(tr("Recovered \u201c%1\u201d. Save it to keep the changes.").arg(info.harnessName));
}

void MainWindow::showHelp(HelpDialog::Page page)
{
    const auto shortcuts = HelpDialog::collectShortcuts(
        this, {{m_schematic, tr("Schematic")}, {m_layout->view(), tr("Layout")}});
    HelpDialog(shortcuts, page, this).exec();
}

void MainWindow::insertBulkhead()
{
    const Selection &s = m_selection->selection();
    if (s.layoutSegments.size() != 1) {
        postStatus(tr("Select one layout segment, where the harness goes through the panel."));
        return;
    }
    insertBulkheadAt(*s.layoutSegments.begin(), {});
}

void MainWindow::insertBulkheadAt(const QString &segmentId, const QString &panelId)
{
    HarnessModel *model = m_document->model();
    BulkheadDialog dialog(model, segmentId, m_layout->vehicleView()->package(), panelId, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QSet<QString> added;
    auto command = app::insertBulkhead(model, dialog.plan(), dialog.placement(), &added);
    if (!command)
        return;
    ModuleSync sync;
    {
        // The bulkhead and the modules and sheets it makes: one undo step.
        UndoBatch batch(m_document->undoStack(), tr("Insert bulkhead"));
        batch.push(std::move(command));
        batch.push(app::syncModuleSheets(model, &sync));
    }
    QStringList parts;
    for (const calc::BulkheadHousing &h : dialog.plan().housings)
        parts << tr("%1 / %2").arg(h.receptacle.partNumber, h.plug.partNumber);
    int wires = 0;
    for (const calc::BulkheadHousing &h : dialog.plan().housings)
        wires += int(h.cavities.size());
    postStatus(tr("Inserted a bulkhead: %1, carrying %n wire(s).", nullptr, wires).arg(parts.join(u", ")) + u' '
               + (sync.notes + sync.conflicts).join(u' '));
    Selection selection;
    selection.connectors = added;
    m_selection->setSelection(selection);
}

void MainWindow::syncModuleSheets()
{
    ModuleSync sync;
    auto command = app::syncModuleSheets(m_document->model(), &sync);
    if (command)
        m_document->undoStack()->push(command.release());
    QStringList text = sync.notes + sync.conflicts;
    if (text.isEmpty())
        text << (m_document->model()->harness().modules.empty()
                     ? tr("No modules: insert a bulkhead to split the harness into modules.")
                     : tr("The module sheets are up to date."));
    postStatus(text.join(u' '));
}

void MainWindow::editLibrary()
{
    LibraryDialog dialog(m_document->model()->userLibrary(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    if (!libraryStore::saveUserLibrary(dialog.library(), &error))
        QMessageBox::warning(this, tr("Parts Library"), error);
    m_document->model()->setUserLibrary(dialog.library());
}

void MainWindow::showSelectionStatus()
{
    const Selection &s = m_selection->selection();
    const Harness &h = m_document->model()->harness();
    if (s.wires.size() == 1 && s.connectors.isEmpty() && s.splices.isEmpty() && s.freeEnds.isEmpty()) {
        if (const Wire *w = m_document->model()->find<Wire>(*s.wires.begin())) {
            const WireLengthText length =
                describeWireLength(h, *w, calc::wireLength(h, calc::LayoutGraph(h), *w));
            statusBar()->showMessage(tr("Wire %1 — cut length %2. %3")
                                         .arg(describeWire(h, *w), length.headline, length.detail));
        }
    } else if (!s.isEmpty()) {
        statusBar()->showMessage(tr("%n item(s) selected", nullptr,
                                    int(s.wires.size() + s.connectors.size() + s.splices.size() + s.freeEnds.size()
                                        + s.layoutNodes.size() + s.layoutSegments.size()
                                        + s.notes.size())));
    } else {
        statusBar()->clearMessage();
    }
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == qApp && event->type() == QEvent::FileOpen) {
        const QString path = static_cast<QFileOpenEvent *>(event)->file();
        if (!path.isEmpty() && maybeSave())
            openFile(path);
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

bool MainWindow::openFile(const QString &path)
{
    QString error;
    if (!m_document->open(path, &error)) {
        QMessageBox::critical(this, tr("Open failed"), error);
        return false;
    }
    addRecentFile(path);
    postStatus(tr("Opened %1").arg(QDir::toNativeSeparators(path)));
    return true;
}

void MainWindow::newFile()
{
    if (maybeSave())
        m_document->newHarness();
}

void MainWindow::openWithDialog()
{
    if (!maybeSave())
        return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Open harness"), {}, fileFilter());
    if (!path.isEmpty())
        openFile(path);
}

bool MainWindow::save()
{
    if (m_document->filePath().isEmpty())
        return saveAs();
    return saveTo(m_document->filePath());
}

bool MainWindow::saveAs()
{
    QString path = QFileDialog::getSaveFileName(this, tr("Save harness"), m_document->filePath(),
                                                fileFilter());
    if (path.isEmpty())
        return false;
    const QString suffix = QLatin1Char('.') + io::kFileExtension;
    if (!path.endsWith(suffix, Qt::CaseInsensitive))
        path += suffix;
    return saveTo(path);
}

void MainWindow::exportPdf()
{
    const Harness &harness = m_document->model()->harness();
    const QList<QPageSize::PageSizeId> sizes = {QPageSize::Letter, QPageSize::Tabloid, QPageSize::A4, QPageSize::A3};
    const QStringList names = {tr("Letter (8.5 \u00d7 11 in)"), tr("Tabloid (11 \u00d7 17 in)"), tr("A4"), tr("A3")};
    const auto defaultSize = harness.info.units == Units::Inches ? QPageSize::Letter : QPageSize::A4;
    QSettings settings;
    const auto stored = QPageSize::PageSizeId(settings.value(QStringLiteral("export/pdfPageSize"), int(defaultSize)).toInt());
    bool ok = false;
    const QString choice = QInputDialog::getItem(this, tr("Export Build Package"),
                                                 tr("Page size (printed in landscape):"), names,
                                                 int(std::max(qsizetype(0), sizes.indexOf(stored))), false, &ok);
    if (!ok)
        return;
    const QPageSize::PageSizeId size = sizes[names.indexOf(choice)];
    settings.setValue(QStringLiteral("export/pdfPageSize"), int(size));

    const QFileInfo file(m_document->filePath());
    QString base = m_document->filePath().isEmpty() ? harness.info.name : file.completeBaseName();
    base.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    if (base.trimmed().isEmpty())
        base = QStringLiteral("harness");
    const QString startDir = m_document->filePath().isEmpty() ? QDir::homePath() : file.absolutePath();
    QString path = QFileDialog::getSaveFileName(this, tr("Export Build Package"),
                                                QDir(startDir).filePath(base + QStringLiteral(".pdf")),
                                                tr("PDF files (*.pdf)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
        path += QStringLiteral(".pdf");

    PdfExportOptions options;
    options.pageSize = QPageSize(size);
    options.showBundleDiameters = settings.value(QStringLiteral("view/bundleDiameters"), true).toBool();
    QString error;
    const int sheets = exportBuildPackage(*m_document->model(), path, options, &error);
    if (sheets == 0) {
        QMessageBox::critical(this, tr("Export failed"), error);
        return;
    }
    postStatus(tr("Exported %n sheet(s) to %1", nullptr, sheets).arg(QDir::toNativeSeparators(path)));
}

bool MainWindow::saveTo(const QString &path)
{
    QString error;
    if (!m_document->saveAs(path, &error)) {
        QMessageBox::critical(this, tr("Save failed"), error);
        return false;
    }
    addRecentFile(path);
    postStatus(tr("Saved %1").arg(QDir::toNativeSeparators(path)));
    return true;
}

bool MainWindow::maybeSave()
{
    if (!m_document->isModified())
        return true;
    const auto answer = QMessageBox::warning(
        this, tr("Unsaved changes"), tr("The harness has unsaved changes. Save them?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (maybeSave()) {
        savePanelState();
        event->accept();
    } else {
        event->ignore();
    }
}

void MainWindow::postStatus(const QString &message)
{
    m_statusLog->post(message);
    // Folded or hidden, the Status panel's header or strip still says the latest.
    m_status->setTitle(message.isEmpty() ? tr("Status") : tr("Status: %1").arg(message));
}

void MainWindow::savePanelState()
{
    QSettings settings;
    const int width = m_panels->isFolded() ? m_panels->openWidth() : m_canvasSplit->sizes().value(1);
    auto *openArea = m_panels->findChild<QSplitter *>(QStringLiteral("panelOpenArea"));
    const int height = m_status->isFolded() || !openArea ? m_status->openHeight() : openArea->sizes().value(1);
    settings.setValue(QLatin1String(kPanelsFoldedKey), m_panels->isFolded());
    settings.setValue(QLatin1String(kPanelsWidthKey), width);
    const QWidget *current = m_panels->currentPanel();
    settings.setValue(QLatin1String(kPanelsTabKey), current == m_projectTree ? 0 : current == m_problemsPage ? 2 : 1);
    settings.setValue(QLatin1String(kStatusFoldedKey), m_status->isFolded());
    settings.setValue(QLatin1String(kStatusHeightKey), height);
}

void MainWindow::restorePanelState()
{
    const QSettings settings;
    const int width = settings.value(QLatin1String(kPanelsWidthKey), 360).toInt();
    const int height = settings.value(QLatin1String(kStatusHeightKey), 120).toInt();
    if (width > 0)
        m_canvasSplit->setSizes({1400 - width, width});
    if (auto *openArea = m_panels->findChild<QSplitter *>(QStringLiteral("panelOpenArea")); openArea && height > 0)
        openArea->setSizes({800 - height, height});
    const int tab = settings.value(QLatin1String(kPanelsTabKey), 1).toInt();
    m_panels->showPanel(tab == 0 ? m_projectTree : tab == 2 ? m_problemsPage : m_propertiesPage);
    if (settings.value(QLatin1String(kPanelsFoldedKey), false).toBool())
        m_panels->setFolded(true);
    if (settings.value(QLatin1String(kStatusFoldedKey), false).toBool())
        m_status->setFolded(true);
    m_panels->setOpenWidth(std::max(width, 160));
    m_status->setOpenHeight(std::max(height, 60));
}

void MainWindow::addRecentFile(const QString &path)
{
    QSettings settings;
    QStringList files = settings.value(kRecentFilesKey).toStringList();
    const QString absolute = QFileInfo(path).absoluteFilePath();
    files.removeAll(absolute);
    files.prepend(absolute);
    while (files.size() > kMaxRecentFiles)
        files.removeLast();
    settings.setValue(kRecentFilesKey, files);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    m_recentMenu->clear();
    const QStringList files = QSettings().value(kRecentFilesKey).toStringList();
    for (const QString &path : files) {
        m_recentMenu->addAction(QDir::toNativeSeparators(path), this, [this, path] {
            if (maybeSave())
                openFile(path);
        });
    }
    if (!files.isEmpty()) {
        m_recentMenu->addSeparator();
        m_recentMenu->addAction(tr("&Clear list"), this, [this] {
            QSettings().remove(kRecentFilesKey);
            rebuildRecentMenu();
        });
    }
    m_recentMenu->setEnabled(!files.isEmpty());
}

namespace {
constexpr int kKindRole = Qt::UserRole; // "modules", "connectors", "splices", "freeEnds", "wires"
constexpr int kIdRole = Qt::UserRole + 1; // the item's id; empty on a group
const QString kNoModule = u"<none>"_s; // Modules group: the items in no module
} // namespace

void MainWindow::refreshProjectTree()
{
    const Harness &h = m_document->model()->harness();
    // Groups stay open or closed as the user left them.
    QSet<QString> known, open;
    if (const QTreeWidgetItem *oldRoot = m_projectTree->topLevelItem(0)) {
        for (int i = 0; i < oldRoot->childCount(); ++i) {
            const QString kind = oldRoot->child(i)->data(0, kKindRole).toString();
            known.insert(kind);
            if (oldRoot->child(i)->isExpanded())
                open.insert(kind);
        }
    }
    m_projectTree->clear();
    auto *root = new QTreeWidgetItem(m_projectTree, {h.info.name.isEmpty() ? tr("(unnamed)") : h.info.name});
    auto group = [&](const QString &kind, const QString &text) {
        auto *item = new QTreeWidgetItem(root, {text});
        item->setData(0, kKindRole, kind);
        item->setToolTip(0, tr("Click to select all of these and show them in the schematic and layout"));
        return item;
    };
    auto entry = [](QTreeWidgetItem *parent, const QString &text, const QString &id) {
        auto *item = new QTreeWidgetItem(parent, {text});
        item->setData(0, kKindRole, parent->data(0, kKindRole));
        item->setData(0, kIdRole, id);
    };

    if (!h.modules.empty()) {
        QTreeWidgetItem *modules = group(u"modules"_s, tr("Modules (%1)").arg(h.modules.size()));
        auto count = [&](const QString &moduleId) {
            int n = 0;
            for (const Connector &c : h.connectors)
                n += c.moduleId == moduleId;
            for (const Splice &s : h.splices)
                n += s.moduleId == moduleId;
            for (const FreeEnd &f : h.freeEnds)
                n += f.moduleId == moduleId;
            return n;
        };
        for (const Module &m : h.modules)
            entry(modules, tr("%1 - %n item(s)", nullptr, count(m.id)).arg(m.name.isEmpty() ? tr("(unnamed)") : m.name),
                  m.id);
        int loose = 0;
        for (const Connector &c : h.connectors)
            loose += !findModule(h, c.moduleId);
        for (const Splice &s : h.splices)
            loose += !findModule(h, s.moduleId);
        for (const FreeEnd &f : h.freeEnds)
            loose += !findModule(h, f.moduleId);
        if (loose > 0)
            entry(modules, tr("In no module - %n item(s)", nullptr, loose), kNoModule);
    }
    QTreeWidgetItem *connectors = group(u"connectors"_s, tr("Connectors (%1)").arg(h.connectors.size()));
    for (const Connector &c : h.connectors)
        entry(connectors, tr("%1 - %n pin(s)", nullptr, int(c.pins.size())).arg(c.label), c.id);
    QTreeWidgetItem *splices = group(u"splices"_s, tr("Splices (%1)").arg(h.splices.size()));
    for (const Splice &s : h.splices)
        entry(splices, s.label.isEmpty() ? tr("(no label)") : s.label, s.id);
    QTreeWidgetItem *ends = group(u"freeEnds"_s, tr("Flying leads and eyelets (%1)").arg(h.freeEnds.size()));
    for (const FreeEnd &f : h.freeEnds)
        entry(ends,
              f.label.isEmpty() ? freeEndKindName(f.kind) : tr("%1 (%2)").arg(f.label, freeEndKindName(f.kind).toLower()),
              f.id);
    QTreeWidgetItem *wires = group(u"wires"_s, tr("Wires (%1)").arg(h.wires.size()));
    for (const Wire &w : h.wires)
        entry(wires, w.circuitId.isEmpty() ? w.name : tr("%1 %2").arg(w.circuitId, w.name), w.id);
    new QTreeWidgetItem(root, {tr("Layout: %1 node(s), %2 segment(s)")
                                   .arg(h.layoutNodes.size())
                                   .arg(h.layoutSegments.size())});
    root->setExpanded(true);
    for (int i = 0; i < root->childCount(); ++i) {
        QTreeWidgetItem *item = root->child(i);
        const QString kind = item->data(0, kKindRole).toString();
        item->setExpanded(known.contains(kind) ? open.contains(kind) : kind != u"wires"_s); // wires: long
    }
}

void MainWindow::locateProjectItem(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const QString kind = item->data(0, kKindRole).toString();
    if (kind.isEmpty())
        return;
    const QString id = item->data(0, kIdRole).toString();
    const Harness &h = m_document->model()->harness();
    Selection selection;
    if (kind == u"modules"_s) {
        // A module: its connectors, splices, leads and wires; the group: every module's.
        auto inScope = [&](const QString &moduleId) {
            if (id.isEmpty())
                return findModule(h, moduleId) != nullptr;
            return id == kNoModule ? !findModule(h, moduleId) : moduleId == id;
        };
        for (const Connector &c : h.connectors) {
            if (inScope(c.moduleId))
                selection.connectors.insert(c.id);
        }
        for (const Splice &s : h.splices) {
            if (inScope(s.moduleId))
                selection.splices.insert(s.id);
        }
        for (const FreeEnd &f : h.freeEnds) {
            if (inScope(f.moduleId))
                selection.freeEnds.insert(f.id);
        }
        for (const Wire &w : h.wires) {
            const QString wireModule = moduleOfWire(h, w);
            if (!wireCrossesModules(h, w) && inScope(wireModule))
                selection.wires.insert(w.id);
        }
    }
    QSet<QString> *set = kind == u"connectors"_s ? &selection.connectors
                         : kind == u"splices"_s  ? &selection.splices
                         : kind == u"freeEnds"_s ? &selection.freeEnds
                                                 : &selection.wires;
    if (kind == u"modules"_s) {
        // selected above
    } else if (!id.isEmpty()) {
        set->insert(id);
    } else if (set == &selection.connectors) {
        for (const Connector &c : h.connectors)
            set->insert(c.id);
    } else if (set == &selection.splices) {
        for (const Splice &s : h.splices)
            set->insert(s.id);
    } else if (set == &selection.freeEnds) {
        for (const FreeEnd &f : h.freeEnds)
            set->insert(f.id);
    } else {
        for (const Wire &w : h.wires)
            set->insert(w.id);
    }
    // In the layout, connectors, splices and free ends are points: select those too.
    const QSet<QString> items = selection.connectors + selection.splices + selection.freeEnds;
    for (const LayoutNode &n : h.layoutNodes) {
        bool match = items.contains(n.refId);
        for (const QString &shared : n.sharedRefIds)
            match = match || items.contains(shared);
        if (match)
            selection.layoutNodes.insert(n.id);
    }
    m_selection->setSelection(selection);
    m_schematic->revealSelection();
    m_layout->view()->revealSelection();
}

void MainWindow::updateTitle()
{
    const QString path = m_document->filePath();
    const QString name = path.isEmpty() ? tr("Untitled") : QFileInfo(path).fileName();
    setWindowFilePath(path);
    setWindowTitle(tr("%1[*] - %2").arg(name, QApplication::applicationDisplayName()));
    setWindowModified(m_document->isModified());
}

void MainWindow::showAbout()
{
    QMessageBox::about(
        this, tr("About %1").arg(QApplication::applicationDisplayName()),
        tr("<h3>%1 %2</h3>"
           "<p>Free, open-source wiring harness design software.</p>"
           "<p>This application makes no network connections. Your designs never leave "
           "this computer.</p>"
           "<p>Licensed under the GNU General Public License v3 or later.</p>")
            .arg(QApplication::applicationDisplayName(), QApplication::applicationVersion()));
}

} // namespace tbh::app
