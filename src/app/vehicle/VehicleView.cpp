// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/VehicleView.h"

#include "Document.h"
#include "LibraryStore.h"
#include "SelectionModel.h"
#include "calc/PanelRouter.h"
#include "calc/VehicleFit.h"
#include "calc/VehicleRoute.h"
#include "commands/EditOps.h"
#include "commands/EntityCommands.h"
#include "commands/HarnessCommands.h"
#include "commands/UndoBatch.h"
#include "model/Queries.h"
#include "ui/ComponentDialog.h"
#include "ui/Format.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QTimer>
#include <QUuid>
#include <QMouseEvent>
#include <QPainter>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace tbh::app {

using namespace Qt::StringLiterals;

namespace {

constexpr float kFov = 35.0f; // degrees, vertical
constexpr float kPi = std::numbers::pi_v<float>;

QVector3D toQt(const vehicle::Vec3 &v)
{
    return QVector3D(float(v.x), float(v.y), float(v.z));
}

vehicle::Vec3 toVec(const QVector3D &v)
{
    return {double(v.x()), double(v.y()), double(v.z())};
}

// Stored to a tenth of a millimeter: a click is not more precise than that.
vehicle::Vec3 tidy(const vehicle::Vec3 &v)
{
    auto r = [](double x) { return std::round(x * 10) / 10; };
    return {r(v.x), r(v.y), r(v.z)};
}

double distanceToRun(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const double len2 = QPointF::dotProduct(ab, ab);
    const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    const QPointF d = p - (a + t * ab);
    return std::hypot(d.x(), d.y());
}

const QColor kBody(176, 186, 196);
const QColor kSkin(196, 170, 120);     // the outside of the body
const QColor kPart(70, 110, 160);
const QColor kLoom(214, 120, 30);
const QColor kConnector(190, 40, 150);
const QColor kPoint(30, 30, 30);
const QColor kHarness(46, 158, 72);    // the new harness
const QColor kHarnessNode(20, 100, 40);
const QColor kCrossing(208, 48, 42);   // through a panel with no bulkhead or grommet
const QColor kMount(230, 140, 20);     // a mount holding the loom to the body
const QColor kPin(40, 150, 200);       // a route pin: the route passes here
const QColor kComponent(0, 140, 150);  // a part being added
const QColor kClash(214, 110, 40);     // a part being added that runs into another
constexpr double kPickPx = 8;          // how near a click must be to a point or loom

} // namespace

VehicleView::VehicleView(Document *document, SelectionModel *selection, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_selection(selection)
    , m_vehicle(new QComboBox(this))
    , m_section(new QComboBox(this))
    , m_sectionAt(new QSlider(Qt::Horizontal, this))
    , m_seeThrough(new QCheckBox(tr("See-through body"), this))
    , m_show(new QToolButton(this))
    , m_banner(new QLabel(this))
    , m_bar(new QWidget(this))
    , m_harnessBar(new QWidget(this))
    , m_canvasArea(new QWidget(this))
    , m_side(new QWidget(this))
    , m_componentList(new QListWidget(this))
    , m_unplacedTitle(new QLabel(this))
    , m_unplaced(new QListWidget(this))
    , m_tools(new QButtonGroup(this))
{
    setObjectName(u"vehicleView"_s);
    setMouseTracking(false);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(tr("Vehicle view"));
    setMinimumSize(320, 240);

    m_vehicle->setAccessibleName(tr("Vehicle"));
    m_vehicle->setToolTip(tr("The vehicle this harness is for. Its factory body is reference only and is never "
                             "changed here."));
    m_vehicle->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    auto viewButton = [this](const QString &text, Preset preset, const QString &tip) {
        auto *b = new QToolButton(m_bar);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, [this, preset] { setPreset(preset); });
        return b;
    };
    m_section->addItem(tr("No cut"), int(Section::None));
    m_section->addItem(tr("Cut across"), int(Section::Across));
    m_section->addItem(tr("Cut lengthwise"), int(Section::Lengthwise));
    m_section->addItem(tr("Cut by height"), int(Section::Height));
    m_section->setAccessibleName(tr("Cutaway"));
    m_section->setToolTip(tr("Cut the vehicle away past a plane to see inside: across (front to back), "
                             "lengthwise (side to side) or by height."));
    m_sectionAt->setRange(0, 1000);
    m_sectionAt->setValue(500);
    m_sectionAt->setMaximumWidth(160);
    m_sectionAt->setEnabled(false);
    m_sectionAt->setAccessibleName(tr("Cut position"));
    m_seeThrough->setChecked(true);
    m_show->setText(tr("Show"));
    m_show->setPopupMode(QToolButton::InstantPopup);
    m_show->setAccessibleName(tr("Layers to show"));
    auto *menu = new QMenu(m_show);
    const std::pair<QString, Layer> layers[] = {{tr("Exterior skin"), Skin},
                                                {tr("Body panels"), Body},
                                                {tr("Factory components"), Parts},
                                                {tr("Factory loom routing"), Looms},
                                                {tr("Factory connections"), Connectors},
                                                {tr("Reference points"), Points},
                                                {tr("New harness"), NewHarness}};
    for (const auto &[text, layer] : layers) {
        QAction *a = menu->addAction(text);
        a->setCheckable(true);
        a->setChecked(m_layers & layer);
        a->setData(int(layer));
        connect(a, &QAction::toggled, this, [this, layer](bool on) {
            setLayers(on ? (m_layers | layer) : (m_layers & ~layer));
        });
    }
    m_show->setMenu(menu);

    auto *bar = new QHBoxLayout(m_bar);
    bar->setContentsMargins(4, 2, 4, 2);
    bar->addWidget(new QLabel(tr("Vehicle:"), m_bar));
    bar->addWidget(m_vehicle);
    bar->addSpacing(8);
    bar->addWidget(viewButton(tr("Front"), Preset::Front, tr("Look from the front")));
    bar->addWidget(viewButton(tr("Side"), Preset::Side, tr("Look from the left side")));
    bar->addWidget(viewButton(tr("Top"), Preset::Top, tr("Look down from above")));
    bar->addWidget(viewButton(tr("3/4"), Preset::Iso, tr("Look from the front left, above")));
    bar->addSpacing(8);
    bar->addWidget(m_section);
    bar->addWidget(m_sectionAt);
    bar->addWidget(m_seeThrough);
    bar->addWidget(m_show);
    bar->addStretch();

    // The new harness: tools and commands.
    auto *harnessBar = new QHBoxLayout(m_harnessBar);
    harnessBar->setContentsMargins(4, 0, 4, 2);
    harnessBar->addWidget(new QLabel(tr("New harness:"), m_harnessBar));
    auto toolButton = [this](const QString &text, Tool tool, const QString &tip) {
        auto *b = new QToolButton(m_harnessBar);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(true);
        b->setAutoRaise(true);
        m_tools->addButton(b, int(tool));
        return b;
    };
    harnessBar->addWidget(toolButton(tr("Select"), Tool::Select,
                                     tr("Click a placed point, a routed segment or a component to select it. "
                                        "Drag to turn the view; right-click for more.")));
    harnessBar->addWidget(toolButton(tr("Place"), Tool::Place,
                                     tr("Click on a body panel, factory component or factory connection to put the "
                                        "selected component (with its connectors) or connector, splice, lead or "
                                        "branch point there.")));
    harnessBar->addWidget(toolButton(tr("Route"), Tool::Route,
                                     tr("Click to add a point the selected segment runs through; it goes where it "
                                        "adds the least length.")));
    harnessBar->addWidget(toolButton(tr("Mount"), Tool::Mount,
                                     tr("Click on a body panel to fix a mount (clip, clamp, tie mount) for the selected "
                                        "segment there. Along panels routes the segment through its mounts.")));
    m_tools->button(int(Tool::Select))->setChecked(true);
    connect(m_tools, &QButtonGroup::idClicked, this, [this](int id) { setTool(Tool(id)); });
    auto commandButton = [this](const QString &text, const QString &tip, void (VehicleView::*slot)()) {
        auto *b = new QToolButton(m_harnessBar);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, slot);
        return b;
    };
    harnessBar->addSpacing(8);
    harnessBar->addWidget(commandButton(tr("Clear"),
                                        tr("Take the selected component or point out of the vehicle, or clear the "
                                           "selected segment's route and grommets."),
                                        &VehicleView::clearSelected));
    auto *bulkhead = new QToolButton(m_harnessBar);
    bulkhead->setText(tr("Bulkhead"));
    bulkhead->setToolTip(tr("Insert a bulkhead on the selected segment, where its route goes through a panel."));
    bulkhead->setAutoRaise(true);
    connect(bulkhead, &QToolButton::clicked, this, [this] {
        QString why;
        if (const LayoutSegment *s = selectedSegment(&why))
            emit insertBulkheadRequested(s->id, {});
        else
            emit statusMessage(why);
    });
    harnessBar->addWidget(bulkhead);
    harnessBar->addWidget(commandButton(tr("Grommet"),
                                        tr("Mark a grommet wherever the selected segment goes through a body panel "
                                           "(for a bulkhead instead, use Arrange > Insert Bulkhead)."),
                                        &VehicleView::markGrommets));
    harnessBar->addWidget(commandButton(tr("Along panels"),
                                        tr("Route the selected segments (else every placed one) along the body panels "
                                           "between their ends, through their mounts and grommets. A routed segment's "
                                           "length is its route's unless a measured length is locked on it."),
                                        &VehicleView::routeAlongPanels));
    harnessBar->addWidget(commandButton(tr("Suggest mounts"),
                                        tr("Add mounts on the selected routed segments (else all) so no run between "
                                           "supports is longer than the harness's maximum support spacing."),
                                        &VehicleView::suggestMounts));
    harnessBar->addStretch();
    auto *listToggle = new QToolButton(m_harnessBar);
    listToggle->setText(tr("List"));
    listToggle->setToolTip(tr("Show or hide the components and what is not in the vehicle yet."));
    listToggle->setCheckable(true);
    listToggle->setChecked(true);
    listToggle->setAutoRaise(true);
    connect(listToggle, &QToolButton::toggled, m_side, &QWidget::setVisible);
    harnessBar->addWidget(listToggle);

    // Beside the canvas: the components, and what is not in the vehicle yet.
    m_side->setObjectName(u"vehicleSide"_s);
    m_side->setFixedWidth(240);
    auto *side = new QVBoxLayout(m_side);
    side->setContentsMargins(4, 0, 4, 4);
    auto *componentsTitle = new QLabel(tr("Components being added"), m_side);
    side->addWidget(componentsTitle);
    m_componentList->setObjectName(u"vehicleComponents"_s);
    m_componentList->setAccessibleName(tr("Components being added"));
    m_componentList->setMaximumHeight(130);
    side->addWidget(m_componentList);
    auto *componentButtons = new QHBoxLayout;
    componentButtons->setSpacing(2);
    const std::tuple<QString, QString, void (VehicleView::*)()> componentActions[] = {
        {tr("Add"), tr("Add a component being put in the vehicle, e.g. the ECU"), &VehicleView::addComponent},
        {tr("Edit"), tr("Edit the selected component"), &VehicleView::editComponent},
        {tr("Turn"), tr("Turn the selected component 90 degrees where it mounts"), &VehicleView::turnComponent},
        {tr("Remove"), tr("Remove the selected component; its connectors stay where they are"),
         &VehicleView::removeComponent}};
    for (const auto &[text, tip, slot] : componentActions) {
        auto *b = new QToolButton(m_side);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, slot);
        componentButtons->addWidget(b);
    }
    componentButtons->addStretch();
    side->addLayout(componentButtons);
    m_unplacedTitle->setObjectName(u"vehicleUnplacedTitle"_s);
    m_unplacedTitle->setWordWrap(true);
    side->addWidget(m_unplacedTitle);
    m_unplaced->setObjectName(u"vehicleUnplaced"_s);
    m_unplaced->setAccessibleName(tr("Not in the vehicle yet"));
    m_unplaced->setToolTip(tr("Click one to select it, then Place and click where it goes; the next one is selected "
                              "after it. Double-click to select it and switch to Place."));
    side->addWidget(m_unplaced, 1);
    connect(m_componentList, &QListWidget::itemClicked, this, &VehicleView::selectListItem);
    connect(m_componentList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        selectListItem(item);
        editComponent();
    });
    connect(m_unplaced, &QListWidget::itemClicked, this, &VehicleView::selectListItem);
    connect(m_unplaced, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        selectListItem(item);
        setTool(Tool::Place);
    });
    m_canvasArea->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_canvasArea->setObjectName(u"vehicleCanvas"_s);

    m_banner->setObjectName(u"vehicleBanner"_s);
    m_banner->setWordWrap(true);
    m_banner->setContentsMargins(6, 0, 6, 2);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_bar);
    layout->addWidget(m_harnessBar);
    layout->addWidget(m_banner);
    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(m_canvasArea, 1); // the frame is painted here, below the bars
    body->addWidget(m_side);
    layout->addLayout(body, 1);

    connect(m_vehicle, &QComboBox::activated, this, &VehicleView::choosePackage);
    connect(m_section, &QComboBox::currentIndexChanged, this, [this] {
        m_sectionAt->setEnabled(Section(m_section->currentData().toInt()) != Section::None);
        update();
    });
    connect(m_sectionAt, &QSlider::valueChanged, this, qOverload<>(&QWidget::update));
    connect(m_seeThrough, &QCheckBox::toggled, this, qOverload<>(&QWidget::update));
    HarnessModel *model = m_document->model();
    connect(model, &HarnessModel::harnessReset, this, &VehicleView::syncFromHarness);
    connect(model, &HarnessModel::infoChanged, this, &VehicleView::syncFromHarness);
    for (auto signal : {&HarnessModel::entityAdded, &HarnessModel::entityChanged, &HarnessModel::entityRemoved}) {
        connect(model, signal, this, [this] {
            update();
            scheduleListRefresh();
        });
    }
    connect(model, &HarnessModel::componentsChanged, this, [this] {
        update();
        scheduleListRefresh();
    });
    connect(model, &HarnessModel::harnessReset, this, &VehicleView::scheduleListRefresh);
    if (m_selection) {
        connect(m_selection, &SelectionModel::selectionChanged, this, [this] {
            update();
            syncListsToSelection();
        });
    }
    refreshLists();
    reloadPackages();
}

VehicleView::~VehicleView()
{
    emit packageChanged(nullptr); // whoever holds the package must let go of it now
}

void VehicleView::reloadPackages()
{
    m_warnings.clear();
    m_entries = vehicleLibrary::load(&m_warnings);
    syncFromHarness();
}

const vehicle::Package *VehicleView::package() const
{
    return m_current >= 0 ? &m_entries[size_t(m_current)].package : nullptr;
}

void VehicleView::syncFromHarness()
{
    const QString wanted = m_document->model()->harness().info.vehiclePackage;
    const int previous = m_current;
    m_current = -1;
    const QSignalBlocker block(m_vehicle);
    m_vehicle->clear();
    m_vehicle->addItem(tr("(none)"), QString());
    for (size_t i = 0; i < m_entries.size(); ++i) {
        const vehicle::Package &p = m_entries[i].package;
        m_vehicle->addItem(p.demo ? tr("%1 (demo)").arg(p.title()) : p.title(), p.id);
        if (p.id == wanted)
            m_current = int(i);
    }
    if (!wanted.isEmpty() && m_current < 0)
        m_vehicle->addItem(tr("%1 (not installed)").arg(wanted), wanted);
    m_vehicle->setCurrentIndex(std::max(0, m_vehicle->findData(wanted)));
    if (m_current != previous)
        fit();
    refreshBanner();
    update();
    emit packageChanged(package());
}

void VehicleView::choosePackage(int index)
{
    const QString id = m_vehicle->itemData(index).toString();
    HarnessModel *model = m_document->model();
    HarnessInfo info = model->harness().info;
    if (info.vehiclePackage == id)
        return;
    info.vehiclePackage = id;
    m_document->undoStack()->push(new SetHarnessInfoCommand(model, info)); // syncs back through infoChanged
}

void VehicleView::refreshBanner()
{
    const QString wanted = m_document->model()->harness().info.vehiclePackage;
    QStringList lines = m_warnings;
    if (const vehicle::Package *p = package()) {
        if (p->demo) {
            lines.prepend(tr("Demo body: made-up test geometry for trying the app, not a real vehicle."));
        } else {
            const auto [verify, confirmed] = p->statusCounts();
            lines.prepend(tr("Factory reference, read only. %1 values from documents not yet checked on the car "
                             "[VERIFY]; %2 confirmed [CONFIRMED].")
                              .arg(verify)
                              .arg(confirmed));
        }
        QStringList sources;
        for (const vehicle::Source &s : p->sources)
            sources << (s.detail.isEmpty() ? s.title : tr("%1 (%2)").arg(s.title, s.detail));
        m_banner->setToolTip(sources.isEmpty() ? QString() : tr("Sources:\n%1").arg(sources.join(u'\n')));
    } else if (!wanted.isEmpty()) {
        lines.prepend(tr("This file is for vehicle package \"%1\", which is not installed (put its .json file in %2).")
                          .arg(wanted, vehicleLibrary::userVehicleDir()));
        m_banner->setToolTip(QString());
    } else {
        lines.prepend(tr("Choose the vehicle this harness is for to show its body."));
        m_banner->setToolTip(QString());
    }
    m_banner->setText(lines.join(u'\n'));
}

void VehicleView::setPreset(Preset preset)
{
    switch (preset) {
    case Preset::Front: // x runs rearward: the front is at -x
        m_yaw = kPi;
        m_pitch = 0.05f;
        break;
    case Preset::Side: // the left side is at -y
        m_yaw = -kPi / 2;
        m_pitch = 0.05f;
        break;
    case Preset::Top:
        m_yaw = -kPi / 2;
        m_pitch = kPi / 2 - 0.02f;
        break;
    case Preset::Iso:
        m_yaw = -3 * kPi / 4;
        m_pitch = 0.5f;
        break;
    }
    update();
}

void VehicleView::fit()
{
    const vehicle::Package *p = package();
    if (!p) {
        m_target = QVector3D();
        m_distance = 6000;
        return;
    }
    const auto [lo, hi] = p->bounds();
    m_target = (toQt(lo) + toQt(hi)) / 2;
    const float radius = std::max(1.0f, (toQt(hi) - toQt(lo)).length() / 2);
    m_distance = radius / std::sin(kFov / 2 * kPi / 180) * 0.8f; // the bounding sphere is generous
    update();
}

void VehicleView::setLayers(int layers)
{
    m_layers = layers;
    for (QAction *a : m_show->menu()->actions())
        a->setChecked(m_layers & a->data().toInt());
    update();
}

void VehicleView::setSection(Section section, double fraction)
{
    m_section->setCurrentIndex(m_section->findData(int(section)));
    m_sectionAt->setValue(int(std::lround(std::clamp(fraction, 0.0, 1.0) * 1000)));
    update();
}

void VehicleView::setSeeThrough(bool on)
{
    m_seeThrough->setChecked(on);
}

QRect VehicleView::canvasRect() const
{
    const QRect r = m_canvasArea->geometry();
    return r.isValid() && r.height() > 1 ? r : QRect(0, 0, std::max(1, width()), std::max(1, height()));
}

QVector3D VehicleView::eyePosition() const
{
    const QVector3D dir(std::cos(m_pitch) * std::cos(m_yaw), std::cos(m_pitch) * std::sin(m_yaw), std::sin(m_pitch));
    return m_target + dir * m_distance;
}

QMatrix4x4 VehicleView::viewProjection(const QSize &size) const
{
    QMatrix4x4 projection, view;
    projection.perspective(kFov, float(size.width()) / float(std::max(1, size.height())), m_distance * 0.01f,
                           m_distance * 10);
    view.lookAt(eyePosition(), m_target, QVector3D(0, 0, 1));
    return projection * view;
}

std::optional<QVector4D> VehicleView::sectionPlane() const
{
    const vehicle::Package *p = package();
    const Section section = Section(m_section->currentData().toInt());
    if (!p || section == Section::None)
        return std::nullopt;
    const auto [lo, hi] = p->bounds();
    const float t = float(m_sectionAt->value()) / 1000;
    const int axis = section == Section::Across ? 0 : section == Section::Lengthwise ? 1 : 2;
    const float at = toQt(lo)[axis] + t * (toQt(hi)[axis] - toQt(lo)[axis]);
    QVector3D n;
    n[axis] = 1;
    return QVector4D(n, -at); // keep x (or y, z) <= at
}

bool VehicleView::keptByCut(const QVector3D &p) const
{
    const auto plane = sectionPlane();
    return !plane || QVector3D::dotProduct(plane->toVector3D(), p) + plane->w() <= 0;
}

std::optional<QPointF> VehicleView::toScreen(const QVector3D &p, const QSize &size) const
{
    const QVector4D clip = viewProjection(size) * QVector4D(p, 1);
    if (clip.w() <= 1e-6f)
        return std::nullopt;
    return QPointF((clip.x() / clip.w() + 1) / 2 * size.width(), (1 - clip.y() / clip.w()) / 2 * size.height());
}

std::optional<QPointF> VehicleView::toCanvas(const vehicle::Vec3 &mm) const
{
    return toScreen(toQt(mm), canvasRect().size());
}

std::pair<QVector3D, QVector3D> VehicleView::rayAt(const QPointF &pos) const
{
    const QSize size = canvasRect().size();
    const float x = float(2 * pos.x() / std::max(1, size.width()) - 1);
    const float y = float(1 - 2 * pos.y() / std::max(1, size.height()));
    const QMatrix4x4 inverse = viewProjection(size).inverted();
    QVector4D nearPoint = inverse * QVector4D(x, y, -1, 1);
    QVector4D farPoint = inverse * QVector4D(x, y, 1, 1);
    const QVector3D a = nearPoint.toVector3DAffine();
    const QVector3D b = farPoint.toVector3DAffine();
    return {a, (b - a).normalized()};
}

QImage VehicleView::render(const QSize &size)
{
    const QColor background = palette().color(QPalette::Base);
    m_renderer.begin(size, viewProjection(size), eyePosition(), background);
    const vehicle::Package *p = package();
    if (!p)
        return m_renderer.finish();
    if (const auto plane = sectionPlane())
        m_renderer.setSection(*plane);
    if (m_layers & Parts) {
        for (const vehicle::Part &part : p->parts)
            m_renderer.box(toQt(part.center), toQt(part.size), kPart);
    }
    if (m_layers & Looms) {
        for (const vehicle::Loom &loom : p->looms) {
            for (size_t i = 0; i + 1 < loom.path.size(); ++i)
                m_renderer.line(toQt(loom.path[i]), toQt(loom.path[i + 1]), kLoom, 3);
        }
    }
    if (m_layers & Connectors) {
        for (const vehicle::ConnectorSite &c : p->connectors)
            m_renderer.point(toQt(c.at), kConnector, 9);
    }
    if (m_layers & Points) {
        for (const vehicle::RefPoint &r : p->points)
            m_renderer.point(toQt(r.mm), kPoint, 4);
    }
    if (m_layers & NewHarness)
        drawHarness(*p);
    if (m_layers & Body) {
        QColor body = kBody;
        body.setAlphaF(m_seeThrough->isChecked() ? 0.32 : 1.0);
        for (const vehicle::Panel &panel : p->panels) {
            std::vector<QVector3D> corners;
            for (const QString &id : panel.points)
                corners.push_back(toQt(p->point(id)->mm));
            m_renderer.polygon(corners, body);
        }
    }
    if (m_layers & Skin) {
        // Fainter than the panels: it wraps everything else.
        QColor skin = kSkin;
        skin.setAlphaF(m_seeThrough->isChecked() ? 0.2 : 1.0);
        for (const vehicle::Skin &surface : p->skins) {
            for (const std::array<int, 3> &t : surface.triangles)
                m_renderer.triangle(toQt(surface.vertices[size_t(t[0])]), toQt(surface.vertices[size_t(t[1])]),
                                    toQt(surface.vertices[size_t(t[2])]), skin);
        }
    }
    QImage image = m_renderer.finish();

    // Names: connections always, reference points when shown and few enough to read.
    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing);
    QFont font = painter.font();
    font.setPointSizeF(font.pointSizeF() * 0.85);
    painter.setFont(font);
    painter.setPen(palette().color(QPalette::Text));
    auto label = [&](const vehicle::Vec3 &at, const QString &text) {
        if (!m_renderer.kept(toQt(at)))
            return;
        if (const auto s = m_renderer.project(toQt(at)))
            painter.drawText(*s + QPointF(6, -4), text);
    };
    if (m_layers & Connectors) {
        for (const vehicle::ConnectorSite &c : p->connectors)
            label(c.at, c.type.isEmpty() ? c.name : tr("%1 (%2)").arg(c.name, c.type));
    }
    if ((m_layers & Points) && p->points.size() <= 60) {
        for (const vehicle::RefPoint &r : p->points)
            label(r.mm, r.name.isEmpty() ? r.id : r.name);
    }
    if (m_layers & NewHarness)
        labelHarness(painter);
    return image;
}

void VehicleView::drawHarness(const vehicle::Package &package)
{
    const Harness &h = m_document->model()->harness();
    const Selection selection = m_selection ? m_selection->selection() : Selection{};
    const QColor highlight = palette().color(QPalette::Highlight);
    for (const LayoutSegment &s : h.layoutSegments) {
        const auto route = calc::segmentRoute3d(h, s);
        if (!route)
            continue;
        const bool selected = selection.layoutSegments.contains(s.id);
        for (size_t i = 0; i + 1 < route->size(); ++i)
            m_renderer.line(toQt((*route)[i]), toQt((*route)[i + 1]), selected ? highlight : kHarness, selected ? 6 : 4);
        for (const vehicle::Vec3 &v : s.vehiclePath)
            m_renderer.point(toQt(v), selected ? highlight : kHarnessNode, 5);
    }
    for (const LayoutAccessory &a : h.accessories) {
        if (!a.vehiclePos || (a.kind != AccessoryKind::Mount && a.kind != AccessoryKind::Pin))
            continue;
        const bool selected = selection.accessories.contains(a.id) || a.id == m_handle.accessoryId;
        m_renderer.point(toQt(*a.vehiclePos), selected ? highlight : a.kind == AccessoryKind::Mount ? kMount : kPin,
                         a.kind == AccessoryKind::Mount ? 10 : 7);
    }
    if (m_handle.valid() && m_dragTo) {
        // Where the dragged handle would go, and the taut run through the segment's stops.
        if (const LayoutSegment *s = m_document->model()->find<LayoutSegment>(m_handle.segmentId)) {
            if (const auto route = calc::segmentRoute3d(h, *s)) {
                std::vector<std::pair<double, vehicle::Vec3>> stops{{0, route->front()},
                                                                    {calc::polylineLengthMm(*route), route->back()}};
                for (const LayoutAccessory &a : h.accessories) {
                    if (a.segmentId != s->id || !a.vehiclePos || (a.kind != AccessoryKind::Mount && a.kind != AccessoryKind::Pin))
                        continue;
                    const double along = calc::distanceAlongRoute(*route, *a.vehiclePos);
                    stops.push_back({along, a.id == m_handle.accessoryId ? *m_dragTo : *a.vehiclePos});
                }
                if (m_handle.accessoryId.isEmpty() && m_handle.pathIndex >= 0
                    && m_handle.pathIndex < int(s->vehiclePath.size()))
                    stops.push_back({calc::distanceAlongRoute(*route, s->vehiclePath[size_t(m_handle.pathIndex)]), *m_dragTo});
                if (m_handle.accessoryId.isEmpty() && m_handle.insertAfter >= 0)
                    stops.push_back({m_handle.grabAlongMm, *m_dragTo});
                std::sort(stops.begin(), stops.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
                for (size_t i = 0; i + 1 < stops.size(); ++i)
                    m_renderer.line(toQt(stops[i].second), toQt(stops[i + 1].second), highlight, 2);
            }
        }
        m_renderer.point(toQt(*m_dragTo), highlight, 12);
    }
    for (const LayoutNode &n : h.layoutNodes) {
        if (!n.vehiclePos)
            continue;
        const bool selected = selection.layoutNodes.contains(n.id) || selection.connectors.contains(n.refId)
                              || selection.splices.contains(n.refId) || selection.freeEnds.contains(n.refId);
        m_renderer.point(toQt(*n.vehiclePos), selected ? highlight : kHarnessNode, n.type == LayoutNodeType::Branch ? 6 : 9);
    }
    for (const calc::PanelCrossing &c : calc::panelCrossings(h, package))
        m_renderer.point(toQt(c.at), kCrossing, 12);

    // Components being added: their boxes.
    QSet<QString> clashing;
    for (const calc::ComponentClash &c : calc::componentClashes(h, &package)) {
        clashing.insert(c.componentId);
        if (!c.factoryPart)
            clashing.insert(c.otherId);
    }
    for (const Component &c : h.components) {
        const auto box = calc::componentBox(c);
        if (!box)
            continue;
        const QColor color = selection.components.contains(c.id) ? highlight
                             : clashing.contains(c.id)             ? kClash
                                                                   : kComponent;
        QVector3D corner[8];
        for (int i = 0; i < 8; ++i) {
            QVector3D p = toQt(box->center);
            p += toQt(box->axis[0]) * float((i & 1 ? 1 : -1) * box->half.x);
            p += toQt(box->axis[1]) * float((i & 2 ? 1 : -1) * box->half.y);
            p += toQt(box->axis[2]) * float((i & 4 ? 1 : -1) * box->half.z);
            corner[i] = p;
        }
        static constexpr int kFaces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1},
                                             {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
        for (const auto &f : kFaces)
            m_renderer.polygon({corner[f[0]], corner[f[1]], corner[f[2]], corner[f[3]]}, color);
        // Mounting flanges: flat, under the body, as long as given.
        if (c.flangeLengthMm && *c.flangeLengthMm > c.sizeMm.x) {
            const QVector3D base = toQt(box->center) - toQt(box->axis[2]) * float(box->half.z);
            const QVector3D along = toQt(box->axis[0]) * float(*c.flangeLengthMm / 2);
            const QVector3D across = toQt(box->axis[1]) * float(box->half.y);
            m_renderer.polygon({base - along - across, base + along - across, base + along + across,
                                base - along + across},
                               color.darker(120));
        }
        // Its ports: connectors (green once plugged in), vacuum fittings, service sockets.
        const std::vector<vehicle::Vec3> ports = calc::componentPortPoints(c);
        for (size_t i = 0; i < ports.size(); ++i) {
            const ComponentPort &port = c.ports[i];
            const QColor portColor = port.kind == PortKind::Vacuum    ? QColor(40, 110, 200)
                                     : port.kind == PortKind::Service ? QColor(110, 110, 110)
                                     : port.kind == PortKind::Other   ? QColor(150, 100, 50)
                                     : port.connectorId.isEmpty()     ? QColor(90, 140, 100)
                                                                      : kHarnessNode;
            m_renderer.point(toQt(ports[i]), portColor, 6);
        }
    }
}

void VehicleView::labelHarness(QPainter &painter)
{
    const Harness &h = m_document->model()->harness();
    painter.setPen(kComponent.darker(140));
    for (const Component &c : h.components) {
        const auto box = calc::componentBox(c);
        if (!box)
            continue;
        const vehicle::Vec3 top{box->center.x + box->axis[2].x * box->half.z, box->center.y + box->axis[2].y * box->half.z,
                                box->center.z + box->axis[2].z * box->half.z};
        if (!m_renderer.kept(toQt(top)))
            continue;
        if (const auto s = m_renderer.project(toQt(top)))
            painter.drawText(*s + QPointF(-20, -8),
                             painter.fontMetrics().elidedText(c.sizeConfirmed ? c.name : tr("%1 [VERIFY]").arg(c.name),
                                                              Qt::ElideMiddle, 260));
    }
    // The selected component's ports by name; "?" where the face or spot is not known yet.
    // Ports on faces turned away from the camera are behind the box: no name for those.
    if (const Component *c = selectedComponent()) {
        const std::vector<vehicle::Vec3> ports = calc::componentPortPoints(*c);
        const auto box = calc::componentBox(*c);
        const QVector3D eye = eyePosition();
        painter.setPen(palette().color(QPalette::Text));
        for (size_t i = 0; i < ports.size(); ++i) {
            const ComponentPort &port = c->ports[i];
            if (!m_renderer.kept(toQt(ports[i])))
                continue;
            const calc::FaceAxes f = calc::faceAxes(port.face.value_or(ComponentFace::End));
            const QVector3D outward = toQt(box->axis[f.out]) * float(f.sign);
            if (QVector3D::dotProduct(outward, eye - toQt(ports[i])) <= 0)
                continue;
            const bool known = port.face && port.acrossMm;
            if (const auto s = m_renderer.project(toQt(ports[i])))
                painter.drawText(*s + QPointF(6, 4 + 12 * float(i % 2)), known ? port.name : tr("%1 ?").arg(port.name));
        }
    }
    painter.setPen(kHarnessNode);
    for (const LayoutNode &n : h.layoutNodes) {
        if (!n.vehiclePos || n.type == LayoutNodeType::Branch || !m_renderer.kept(toQt(*n.vehiclePos)))
            continue;
        if (const auto s = m_renderer.project(toQt(*n.vehiclePos)))
            painter.drawText(*s + QPointF(7, 12), nodeName(n));
    }
}

QString VehicleView::nodeName(const LayoutNode &node) const
{
    const HarnessModel *model = m_document->model();
    if (const Connector *c = model->find<Connector>(node.refId))
        return c->label.isEmpty() ? tr("(unlabeled connector)") : c->label;
    if (const Splice *s = model->find<Splice>(node.refId))
        return s->label.isEmpty() ? tr("(unlabeled splice)") : s->label;
    if (const FreeEnd *f = model->find<FreeEnd>(node.refId))
        return f->label.isEmpty() ? tr("(unlabeled lead)") : f->label;
    // A branch point: named by what meets there, else by its segments.
    QStringList items, segments;
    for (const LayoutSegment &s : model->harness().layoutSegments) {
        const QString other = s.nodeA == node.id ? s.nodeB : s.nodeB == node.id ? s.nodeA : QString();
        if (other.isEmpty())
            continue;
        if (!s.label.isEmpty())
            segments << s.label;
        const LayoutNode *o = model->find<LayoutNode>(other);
        if (o && o->type != LayoutNodeType::Branch)
            items << nodeName(*o);
    }
    const QStringList &around = items.isEmpty() ? segments : items;
    if (around.isEmpty())
        return tr("branch point");
    const QString shown = around.mid(0, 3).join(u", ");
    return around.size() > 3 ? tr("branch point (%1 +%2)").arg(shown).arg(around.size() - 3)
                             : tr("branch point (%1)").arg(shown);
}

QString VehicleView::segmentName(const LayoutSegment &segment) const
{
    if (!segment.label.isEmpty())
        return tr("segment %1").arg(segment.label);
    const LayoutNode *a = m_document->model()->find<LayoutNode>(segment.nodeA);
    const LayoutNode *b = m_document->model()->find<LayoutNode>(segment.nodeB);
    if (!a || !b)
        return tr("the segment");
    return tr("the segment %1 – %2").arg(nodeName(*a), nodeName(*b));
}

const LayoutNode *VehicleView::selectedNode(QString *why) const
{
    const Selection s = m_selection ? m_selection->selection() : Selection{};
    const HarnessModel *model = m_document->model();
    if (s.layoutNodes.size() == 1)
        return model->find<LayoutNode>(*s.layoutNodes.begin());
    QString item, name;
    if (s.connectors.size() == 1) {
        item = *s.connectors.begin();
        if (const Connector *c = model->find<Connector>(item))
            name = c->label;
    } else if (s.splices.size() == 1) {
        item = *s.splices.begin();
        if (const Splice *sp = model->find<Splice>(item))
            name = sp->label;
    } else if (s.freeEnds.size() == 1) {
        item = *s.freeEnds.begin();
        if (const FreeEnd *f = model->find<FreeEnd>(item))
            name = f->label;
    }
    if (item.isEmpty()) {
        *why = tr("Select one connector, splice, lead or layout point to place (in the schematic, the Project list or "
                  "the form board).");
        return nullptr;
    }
    for (const LayoutNode &n : model->harness().layoutNodes) {
        if (n.refId == item || std::find(n.sharedRefIds.begin(), n.sharedRefIds.end(), item) != n.sharedRefIds.end())
            return &n;
    }
    *why = tr("%1 is not in the form board yet: place it there first (the \"Not in the layout yet\" list), then here.")
               .arg(name.isEmpty() ? tr("The selected item") : name);
    return nullptr;
}

const LayoutSegment *VehicleView::selectedSegment(QString *why) const
{
    const Selection s = m_selection ? m_selection->selection() : Selection{};
    if (s.layoutSegments.size() != 1) {
        *why = tr("Select one layout segment (here or in the form board).");
        return nullptr;
    }
    return m_document->model()->find<LayoutSegment>(*s.layoutSegments.begin());
}

QString VehicleView::layoutNodeAt(const QPointF &pos) const
{
    QString best;
    double bestDistance = kPickPx;
    const QSize size = canvasRect().size();
    for (const LayoutNode &n : m_document->model()->harness().layoutNodes) {
        if (!n.vehiclePos || !keptByCut(toQt(*n.vehiclePos)))
            continue;
        if (const auto s = toScreen(toQt(*n.vehiclePos), size)) {
            const double d = std::hypot(s->x() - pos.x(), s->y() - pos.y());
            if (d <= bestDistance) {
                bestDistance = d;
                best = n.id;
            }
        }
    }
    return best;
}

VehicleView::RouteHandle VehicleView::routeHandleAt(const QPointF &pos) const
{
    const Harness &h = m_document->model()->harness();
    const QSize size = canvasRect().size();
    RouteHandle best;
    double bestDistance = kPickPx;
    auto consider = [&](const vehicle::Vec3 &at, const RouteHandle &handle) {
        if (!keptByCut(toQt(at)))
            return false;
        const auto s = toScreen(toQt(at), size);
        if (!s)
            return false;
        const double d = std::hypot(s->x() - pos.x(), s->y() - pos.y());
        if (d > bestDistance)
            return false;
        bestDistance = d;
        best = handle;
        return true;
    };
    for (const LayoutAccessory &a : h.accessories) {
        if (a.vehiclePos && (a.kind == AccessoryKind::Mount || a.kind == AccessoryKind::Pin))
            consider(*a.vehiclePos, RouteHandle{a.id, a.segmentId, -1});
    }
    if (best.valid())
        return best; // mounts and pins before the route points under them
    for (const LayoutSegment &s : h.layoutSegments) {
        if (!calc::segmentRoute3d(h, s))
            continue;
        for (size_t i = 0; i < s.vehiclePath.size(); ++i)
            consider(s.vehiclePath[i], RouteHandle{{}, s.id, int(i)});
    }
    if (best.valid())
        return best; // a route point before the run around it
    // Anywhere along a run: the nearest run on screen.
    for (const LayoutSegment &s : h.layoutSegments) {
        const auto run = calc::segmentRoute3d(h, s);
        if (!run)
            continue;
        double along = 0;
        for (size_t i = 0; i + 1 < run->size(); ++i) {
            const vehicle::Vec3 &a = (*run)[i], &b = (*run)[i + 1];
            const double edge = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
            const auto sa = keptByCut(toQt(a)) ? toScreen(toQt(a), size) : std::nullopt;
            const auto sb = keptByCut(toQt(b)) ? toScreen(toQt(b), size) : std::nullopt;
            if (sa && sb) {
                const QPointF d = *sb - *sa;
                const double len2 = d.x() * d.x() + d.y() * d.y();
                const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(pos - *sa, d) / len2, 0.0, 1.0) : 0.0;
                const QPointF nearest = *sa + t * d;
                const double distance = std::hypot(nearest.x() - pos.x(), nearest.y() - pos.y());
                if (distance <= bestDistance) {
                    bestDistance = distance;
                    best = RouteHandle{{}, s.id, -1, int(i), along + t * edge};
                }
            }
            along += edge;
        }
    }
    return best;
}

std::optional<vehicle::Vec3> VehicleView::dragTarget(const QPointF &pos) const
{
    const auto hit = hitAt(pos);
    if (!hit || hit->site)
        return std::nullopt;
    const double standoff =
        routeStandoffMm(m_document->model()->harness(), m_document->model()->library(), m_handle.segmentId);
    return tidy(vehicle::Vec3{hit->at.x + hit->normal.x * standoff, hit->at.y + hit->normal.y * standoff,
                              hit->at.z + hit->normal.z * standoff});
}

void VehicleView::dropRouteHandle()
{
    HarnessModel *model = m_document->model();
    const Harness &h = model->harness();
    const LayoutSegment *segment = model->find<LayoutSegment>(m_handle.segmentId);
    if (!segment || !m_dragTo)
        return;
    const QString segmentId = segment->id;
    const QString name = segmentName(*segment);
    const vehicle::Package *p = package();
    const double standoff = routeStandoffMm(h, model->library(), segmentId);
    const QString panel = p ? calc::supportingPanel(*p, *m_dragTo, standoff, std::max(2.0, standoff / 2)) : QString();
    double offset = 0;
    if (const auto route = calc::segmentRoute3d(h, *segment)) {
        const double routeLength = calc::polylineLengthMm(*route);
        const double scale = routeLength > 0 ? calc::segmentLengthMm(h, *segment) / routeLength : 1;
        offset = std::round(calc::distanceAlongRoute(*route, *m_dragTo) * scale * 10) / 10;
    }
    {
        UndoBatch batch(m_document->undoStack(), tr("Arrange %1").arg(name));
        if (!m_handle.accessoryId.isEmpty()) {
            const LayoutAccessory *a = model->find<LayoutAccessory>(m_handle.accessoryId);
            if (!a)
                return;
            LayoutAccessory moved = *a;
            moved.vehiclePos = m_dragTo;
            moved.panelId = panel;
            moved.offsetMm = offset;
            batch.push(std::make_unique<UpdateEntityCommand<LayoutAccessory>>(model, moved, QString()));
        } else if (!segment->routeAuto) {
            // A route placed by hand (or none yet, a straight run): the point moves, or the run
            // grabbed between two points gets a new one there.
            LayoutSegment moved = *segment;
            if (m_handle.insertAfter >= 0) {
                const size_t at = std::min(size_t(m_handle.insertAfter), moved.vehiclePath.size());
                moved.vehiclePath.insert(moved.vehiclePath.begin() + qsizetype(at), *m_dragTo);
            } else if (m_handle.pathIndex >= 0 && m_handle.pathIndex < int(segment->vehiclePath.size())) {
                moved.vehiclePath[size_t(m_handle.pathIndex)] = *m_dragTo;
            } else {
                return;
            }
            batch.push(std::make_unique<UpdateEntityCommand<LayoutSegment>>(model, moved, QString()));
        } else {
            // A point or the run of the router's route: the route is pinned where it was dropped.
            LayoutAccessory pin;
            pin.id = newId();
            pin.kind = AccessoryKind::Pin;
            pin.segmentId = segmentId;
            pin.offsetMm = offset;
            pin.vehiclePos = m_dragTo;
            pin.panelId = panel;
            batch.push(std::make_unique<AddEntityCommand<LayoutAccessory>>(model, pin, Placements{}, QString()));
        }
        const LayoutSegment *now = model->find<LayoutSegment>(segmentId);
        if (p && now && (now->routeAuto || !m_handle.accessoryId.isEmpty()))
            batch.push(autoRouteSegments(model, *p, {segmentId}));
    }
    if (const LayoutSegment *now = model->find<LayoutSegment>(segmentId)) {
        if (const auto length = calc::segmentLength3dMm(model->harness(), *now))
            emit statusMessage(tr("%1 settled through its mounts and pins: %2 in the vehicle.")
                                   .arg(name, formatLength(*length, model->harness().info.units)));
    }
}

void VehicleView::pushArranged(QUndoCommand *command)
{
    HarnessModel *model = m_document->model();
    std::map<QString, std::optional<vehicle::Vec3>> before;
    for (const LayoutNode &n : model->harness().layoutNodes)
        before[n.id] = n.vehiclePos;
    UndoBatch batch(m_document->undoStack(), command->text());
    batch.push(std::unique_ptr<QUndoCommand>(command));
    QSet<QString> moved;
    for (const LayoutNode &n : model->harness().layoutNodes) {
        const auto it = before.find(n.id);
        if (it == before.end() || it->second != n.vehiclePos)
            moved.insert(n.id);
    }
    if (package() && !moved.isEmpty())
        batch.push(resettleAround(model, *package(), moved));
}

bool VehicleView::dragRouteHandle(const QPointF &from, const QPointF &to)
{
    m_handle = routeHandleAt(from);
    if (!m_handle.valid())
        return false;
    m_dragTo = dragTarget(to);
    const bool dropped = m_dragTo.has_value();
    if (dropped)
        dropRouteHandle();
    m_handle = {};
    m_dragTo.reset();
    update();
    return dropped;
}

QString VehicleView::layoutSegmentAt(const QPointF &pos) const
{
    QString best;
    double bestDistance = kPickPx;
    const QSize size = canvasRect().size();
    const Harness &h = m_document->model()->harness();
    for (const LayoutSegment &s : h.layoutSegments) {
        const auto route = calc::segmentRoute3d(h, s);
        if (!route)
            continue;
        for (size_t i = 0; i + 1 < route->size(); ++i) {
            const auto a = toScreen(toQt((*route)[i]), size);
            const auto b = toScreen(toQt((*route)[i + 1]), size);
            if (!a || !b)
                continue;
            const double d = distanceToRun(pos, *a, *b);
            if (d <= bestDistance) {
                bestDistance = d;
                best = s.id;
            }
        }
    }
    return best;
}

std::optional<VehicleView::Hit> VehicleView::hitAt(const QPointF &pos, const QString &skipComponent) const
{
    const vehicle::Package *p = package();
    if (!p)
        return std::nullopt;
    const QSize size = canvasRect().size();
    const auto [origin, dir] = rayAt(pos);
    const vehicle::Vec3 toCamera = toVec(-dir);
    // A factory connection under the cursor: exactly there.
    if (m_layers & Connectors) {
        const vehicle::ConnectorSite *nearest = nullptr;
        double bestDistance = kPickPx;
        for (const vehicle::ConnectorSite &c : p->connectors) {
            if (!keptByCut(toQt(c.at)))
                continue;
            if (const auto s = toScreen(toQt(c.at), size)) {
                const double d = std::hypot(s->x() - pos.x(), s->y() - pos.y());
                if (d <= bestDistance) {
                    bestDistance = d;
                    nearest = &c;
                }
            }
        }
        if (nearest)
            return Hit{nearest->at, toCamera, nearest->name, true};
    }
    double best = std::numeric_limits<double>::max();
    Hit hit;
    auto consider = [&](double t, const vehicle::Vec3 &normal, const QString &what) {
        if (t > 0 && t < best && keptByCut(origin + dir * float(t))) {
            best = t;
            hit = Hit{toVec(origin + dir * float(t)), normal, what, false};
        }
    };
    if (m_layers & Body) {
        for (const vehicle::Panel &panel : p->panels) {
            if (const auto t = calc::rayToPanel(*p, panel, toVec(origin), toVec(dir))) {
                vehicle::Vec3 n = calc::panelNormal(*p, panel);
                if (n.x * toCamera.x + n.y * toCamera.y + n.z * toCamera.z < 0)
                    n = {-n.x, -n.y, -n.z};
                consider(*t, n, panel.name.isEmpty() ? panel.id : panel.name);
            }
        }
    }
    // Boxes: the near face, or the inside of the far one where the near one is cut away.
    auto considerBox = [&](const calc::Box &box, const QString &what) {
        const auto through = calc::rayThroughBox(box, toVec(origin), toVec(dir));
        if (!through)
            return;
        const auto &[in, out] = *through;
        if (in.t > 0 && keptByCut(origin + dir * float(in.t)))
            consider(in.t, in.normal, what);
        else
            consider(out.t, {-out.normal.x, -out.normal.y, -out.normal.z}, what);
    };
    if (m_layers & Parts) {
        for (const vehicle::Part &part : p->parts)
            considerBox(calc::partBox(part), part.name.isEmpty() ? part.id : part.name);
    }
    if (m_layers & NewHarness) {
        for (const Component &c : m_document->model()->harness().components) {
            if (c.id == skipComponent)
                continue;
            if (const auto box = calc::componentBox(c))
                considerBox(*box, c.name);
        }
    }
    if (best == std::numeric_limits<double>::max())
        return std::nullopt;
    return hit;
}

std::optional<vehicle::Vec3> VehicleView::surfaceAt(const QPointF &pos) const
{
    const auto hit = hitAt(pos);
    if (!hit)
        return std::nullopt;
    if (hit->site)
        return hit->at;
    return vehicle::Vec3{hit->at.x + hit->normal.x * kStandoffMm, hit->at.y + hit->normal.y * kStandoffMm,
                         hit->at.z + hit->normal.z * kStandoffMm};
}

QString VehicleView::componentAt(const QPointF &pos) const
{
    const auto [origin, dir] = rayAt(pos);
    QString best;
    double bestT = std::numeric_limits<double>::max();
    for (const Component &c : m_document->model()->harness().components) {
        const auto box = calc::componentBox(c);
        if (!box)
            continue;
        if (const auto through = calc::rayThroughBox(*box, toVec(origin), toVec(dir))) {
            const double t = through->first.t > 0 ? through->first.t : through->second.t;
            if (t > 0 && t < bestT && keptByCut(origin + dir * float(t))) {
                bestT = t;
                best = c.id;
            }
        }
    }
    return best;
}

std::optional<std::pair<QString, QString>> VehicleView::crossingAt(const QPointF &pos) const
{
    const vehicle::Package *p = package();
    if (!p)
        return std::nullopt;
    const QSize size = canvasRect().size();
    const Harness &h = m_document->model()->harness();
    std::optional<std::pair<QString, QString>> best;
    double bestDistance = kPickPx + 2;
    for (const LayoutSegment &s : h.layoutSegments) {
        for (const calc::PanelCrossing &c : calc::segmentCrossings(h, s, *p)) {
            if (const auto at = toScreen(toQt(c.at), size)) {
                const double d = std::hypot(at->x() - pos.x(), at->y() - pos.y());
                if (d <= bestDistance) {
                    bestDistance = d;
                    best = std::pair{s.id, c.panelId};
                }
            }
        }
    }
    return best;
}

const Component *VehicleView::selectedComponent() const
{
    if (!m_selection || m_selection->selection().components.size() != 1)
        return nullptr;
    const QString id = *m_selection->selection().components.begin();
    for (const Component &c : m_document->model()->harness().components) {
        if (c.id == id)
            return &c;
    }
    return nullptr;
}

const Component *VehicleView::componentHolding(const QString &connectorId) const
{
    if (connectorId.isEmpty())
        return nullptr;
    for (const Component &c : m_document->model()->harness().components) {
        if (std::any_of(c.ports.begin(), c.ports.end(),
                        [&](const ComponentPort &p) { return p.connectorId == connectorId; }))
            return &c;
    }
    return nullptr;
}

QUndoCommand *VehicleView::componentCommand(const Component &component, const QString &text)
{
    HarnessModel *model = m_document->model();
    auto *macro = new QUndoCommand(text);
    std::vector<Component> components = model->harness().components;
    for (Component &c : components) {
        if (c.id == component.id)
            c = component;
    }
    new SetComponentsCommand(model, components, {}, macro);
    // The layout points of the connectors plugged into it, onto their ports.
    const std::vector<vehicle::Vec3> at = calc::componentPortPoints(component);
    for (size_t i = 0; i < at.size(); ++i) {
        if (component.ports[i].connectorId.isEmpty())
            continue;
        for (const LayoutNode &n : model->harness().layoutNodes) {
            if (n.refId != component.ports[i].connectorId)
                continue;
            LayoutNode moved = n;
            moved.vehiclePos = tidy(at[i]);
            moved.vehicleEstimated = false; // follows its component (flagged there when estimated)
            if (moved != n)
                new UpdateEntityCommand<LayoutNode>(model, moved, {}, macro);
        }
    }
    return macro;
}

bool VehicleView::placeComponent(Component component, const QPointF &pos)
{
    const auto hit = hitAt(pos, component.id);
    if (!hit) {
        emit statusMessage(tr("Click on a body panel, a factory component or a factory connection to place %1.")
                               .arg(component.name));
        return false;
    }
    const QString next = unplacedAfter(u"c:"_s + component.id);
    Component placed = component;
    placed.vehicleEstimated = false; // placed by hand
    placed.up = hit->normal;
    placed.vehiclePos = tidy(calc::componentCenterOn(component.sizeMm, hit->at, hit->normal));
    pushArranged(componentCommand(placed, tr("Place %1 in the vehicle").arg(component.name)));
    QStringList connectors;
    for (const ComponentPort &port : component.ports) {
        if (const Connector *c = m_document->model()->find<Connector>(port.connectorId))
            connectors << c->label;
    }
    const QString verify = component.sizeConfirmed ? QString() : tr(" Its size is not measured yet [VERIFY].");
    emit statusMessage(connectors.isEmpty()
                           ? tr("Placed %1 on the %2.%3").arg(component.name, hit->what, verify)
                           : tr("Placed %1 on the %2, with %3 on it.%4")
                                 .arg(component.name, hit->what, connectors.join(u", "), verify));
    if (!next.isEmpty())
        selectKey(next);
    return true;
}

void VehicleView::setTool(Tool tool)
{
    m_tool = tool;
    if (QAbstractButton *b = m_tools->button(int(tool)))
        b->setChecked(true);
    setCursor(tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
}

bool VehicleView::clickAt(const QPointF &pos)
{
    HarnessModel *model = m_document->model();
    const Harness &h = model->harness();
    if (m_tool == Tool::Select) {
        if (!m_selection)
            return false;
        Selection selection;
        if (const RouteHandle handle = routeHandleAt(pos); !handle.accessoryId.isEmpty())
            selection.accessories.insert(handle.accessoryId);
        else if (const QString node = layoutNodeAt(pos); !node.isEmpty())
            selection.layoutNodes.insert(node);
        else if (const QString segment = layoutSegmentAt(pos); !segment.isEmpty())
            selection.layoutSegments.insert(segment);
        else if (const QString component = componentAt(pos); !component.isEmpty())
            selection.components.insert(component);
        m_selection->setSelection(selection);
        return !selection.isEmpty();
    }
    if (!package()) {
        emit statusMessage(tr("Choose the vehicle first."));
        return false;
    }
    QString why;
    if (m_tool == Tool::Mount) {
        const LayoutSegment *segment = selectedSegment(&why);
        if (!segment) {
            emit statusMessage(why);
            return false;
        }
        const auto hit = hitAt(pos);
        if (!hit || hit->site) {
            emit statusMessage(tr("Click on a body panel to fix a mount for %1 there.").arg(segmentName(*segment)));
            return false;
        }
        const double standoff = routeStandoffMm(h, model->library(), segment->id);
        const vehicle::Vec3 at{hit->at.x + hit->normal.x * standoff, hit->at.y + hit->normal.y * standoff,
                               hit->at.z + hit->normal.z * standoff};
        LayoutAccessory mount;
        mount.id = newId();
        mount.kind = AccessoryKind::Mount;
        mount.segmentId = segment->id;
        mount.vehiclePos = tidy(at);
        mount.panelId = calc::supportingPanel(*package(), at, standoff, std::max(2.0, standoff / 2));
        if (const auto route = calc::segmentRoute3d(h, *segment)) {
            const double routeLength = calc::polylineLengthMm(*route);
            const double scale = routeLength > 0 ? calc::segmentLengthMm(h, *segment) / routeLength : 1;
            mount.offsetMm = std::round(calc::distanceAlongRoute(*route, at) * scale * 10) / 10;
        }
        const QString segmentId = segment->id;
        {
            UndoBatch batch(m_document->undoStack(), tr("Add mount on %1").arg(segmentName(*segment)));
            batch.push(std::make_unique<AddEntityCommand<LayoutAccessory>>(model, mount, Placements{}, QString()));
            batch.push(resettleAround(model, *package(), {}, {segmentId}));
        }
        emit statusMessage(tr("Mount fixed for %1; Along panels routes it through.").arg(segmentName(*segment)));
        return true;
    }
    if (m_tool == Tool::Place) {
        if (const Component *component = selectedComponent())
            return placeComponent(*component, pos);
        const LayoutNode *node = selectedNode(&why);
        if (!node) {
            emit statusMessage(why);
            return false;
        }
        if (const Component *holder = componentHolding(node->refId)) {
            emit statusMessage(tr("%1 is on the component %2: place %2, and its connectors go with it.")
                                   .arg(nodeName(*node), holder->name));
            return false;
        }
        const QString next = unplacedAfter(u"n:"_s + node->id);
        const auto at = surfaceAt(pos);
        if (!at) {
            emit statusMessage(tr("Click on a body panel, a factory component or a factory connection to place %1.")
                                   .arg(nodeName(*node)));
            return false;
        }
        LayoutNode placed = *node;
        placed.vehiclePos = tidy(*at);
        placed.vehicleEstimated = false; // placed by hand
        const QString name = nodeName(*node);
        pushArranged(new UpdateEntityCommand<LayoutNode>(model, placed, tr("Place %1 in the vehicle").arg(name)));
        emit statusMessage(tr("Placed %1 at x %2, y %3, z %4 mm.")
                               .arg(name)
                               .arg(placed.vehiclePos->x, 0, 'f', 0)
                               .arg(placed.vehiclePos->y, 0, 'f', 0)
                               .arg(placed.vehiclePos->z, 0, 'f', 0));
        if (!next.isEmpty())
            selectKey(next);
        return true;
    }
    const LayoutSegment *segment = selectedSegment(&why);
    if (!segment) {
        emit statusMessage(why);
        return false;
    }
    const auto at = surfaceAt(pos);
    if (!at) {
        emit statusMessage(tr("Click on a body panel, a factory component or a factory connection to route %1 there.")
                               .arg(segmentName(*segment)));
        return false;
    }
    LayoutSegment routed = *segment;
    const auto route = calc::segmentRoute3d(h, *segment);
    const size_t index = route ? calc::routeInsertIndex(*route, *at) : routed.vehiclePath.size();
    routed.vehiclePath.insert(routed.vehiclePath.begin() + qsizetype(index), tidy(*at));
    routed.routeAuto = false; // placed by hand: the router leaves it be
    const QString name = segmentName(*segment);
    m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(model, routed, tr("Route %1").arg(name)));
    if (const auto length = calc::segmentLength3dMm(model->harness(), routed))
        emit statusMessage(tr("Routed %1 through %n point(s); it is %2 long in the vehicle.", nullptr,
                              int(routed.vehiclePath.size()))
                               .arg(name, formatLength(*length, h.info.units)));
    else
        emit statusMessage(tr("Routed %1 through %n point(s); place both its ends to see its length.", nullptr,
                              int(routed.vehiclePath.size()))
                               .arg(name));
    return true;
}

void VehicleView::clearSelected()
{
    HarnessModel *model = m_document->model();
    // A selected mount or route pin: it goes, and the router's route settles without it.
    if (m_selection && m_selection->selection().accessories.size() == 1) {
        const LayoutAccessory *a = model->find<LayoutAccessory>(*m_selection->selection().accessories.begin());
        if (a && (a->kind == AccessoryKind::Mount || a->kind == AccessoryKind::Pin)) {
            const QString segmentId = a->segmentId;
            const bool mount = a->kind == AccessoryKind::Mount;
            {
                UndoBatch batch(m_document->undoStack(), mount ? tr("Remove mount") : tr("Remove route pin"));
                batch.push(std::make_unique<RemoveEntityCommand<LayoutAccessory>>(model, a->id, QString()));
                if (package())
                    batch.push(resettleAround(model, *package(), {}, {segmentId}));
            }
            m_selection->setSelection({});
            emit statusMessage(mount ? tr("Removed the mount.") : tr("Removed the route pin."));
            return;
        }
    }
    if (const Component *component = selectedComponent()) {
        if (!component->vehiclePos) {
            emit statusMessage(tr("%1 is not placed in the vehicle.").arg(component->name));
            return;
        }
        auto *macro = new QUndoCommand(tr("Take %1 out of the vehicle").arg(component->name));
        Component out = *component;
        out.vehiclePos.reset();
        std::vector<Component> components = model->harness().components;
        for (Component &c : components) {
            if (c.id == out.id)
                c = out;
        }
        new SetComponentsCommand(model, components, {}, macro);
        for (const LayoutNode &n : model->harness().layoutNodes) {
            if (n.vehiclePos && componentHolding(n.refId) == component) {
                LayoutNode cleared = n;
                cleared.vehiclePos.reset();
                new UpdateEntityCommand<LayoutNode>(model, cleared, {}, macro);
            }
        }
        const QString name = component->name;
        m_document->undoStack()->push(macro);
        emit statusMessage(tr("Took %1 and its connectors out of the vehicle.").arg(name));
        return;
    }
    QString why;
    if (const LayoutSegment *segment = selectedSegment(&why)) {
        if (segment->vehiclePath.empty() && segment->grommetPanels.isEmpty()) {
            emit statusMessage(tr("%1 has no route points or grommets to clear.").arg(segmentName(*segment)));
            return;
        }
        LayoutSegment cleared = *segment;
        cleared.vehiclePath.clear();
        cleared.grommetPanels.clear();
        cleared.routeAuto = false;
        const QString name = segmentName(*segment); // before the model changes
        UndoBatch batch(m_document->undoStack(), tr("Clear the vehicle route of %1").arg(name));
        batch.push(std::make_unique<UpdateEntityCommand<LayoutSegment>>(model, cleared, QString()));
        QStringList pins;
        for (const LayoutAccessory &a : model->harness().accessories) {
            if (a.kind == AccessoryKind::Pin && a.segmentId == cleared.id)
                pins << a.id;
        }
        for (const QString &id : pins)
            batch.push(std::make_unique<RemoveEntityCommand<LayoutAccessory>>(model, id, QString()));
        emit statusMessage(tr("Cleared the route and grommets of %1.").arg(name));
        return;
    }
    const LayoutNode *node = selectedNode(&why);
    if (!node) {
        emit statusMessage(tr("Select a placed point or a routed segment to clear."));
        return;
    }
    if (!node->vehiclePos) {
        emit statusMessage(tr("%1 is not placed in the vehicle.").arg(nodeName(*node)));
        return;
    }
    if (const Component *holder = componentHolding(node->refId)) {
        emit statusMessage(tr("%1 is on the component %2: take %2 out instead.").arg(nodeName(*node), holder->name));
        return;
    }
    LayoutNode cleared = *node;
    cleared.vehiclePos.reset();
    const QString name = nodeName(*node); // before the model changes
    m_document->undoStack()->push(
        new UpdateEntityCommand<LayoutNode>(model, cleared, tr("Take %1 out of the vehicle").arg(name)));
    emit statusMessage(tr("Took %1 out of the vehicle.").arg(name));
}

void VehicleView::markGrommets()
{
    const vehicle::Package *p = package();
    QString why;
    const LayoutSegment *segment = selectedSegment(&why);
    if (!p || !segment) {
        emit statusMessage(p ? why : tr("Choose the vehicle first."));
        return;
    }
    LayoutSegment marked = *segment;
    QStringList names;
    for (const calc::PanelCrossing &c : calc::segmentCrossings(m_document->model()->harness(), *segment, *p)) {
        if (marked.grommetPanels.contains(c.panelId))
            continue;
        marked.grommetPanels << c.panelId;
        for (const vehicle::Panel &panel : p->panels) {
            if (panel.id == c.panelId)
                names << (panel.name.isEmpty() ? panel.id : panel.name);
        }
    }
    if (names.isEmpty()) {
        emit statusMessage(segment->grommetPanels.isEmpty()
                               ? tr("%1 does not go through a body panel.").arg(segmentName(*segment))
                               : tr("%1 already has its grommets marked.").arg(segmentName(*segment)));
        return;
    }
    const QString name = segmentName(*segment); // before the model changes
    m_document->undoStack()->push(
        new UpdateEntityCommand<LayoutSegment>(m_document->model(), marked, tr("Grommet %1").arg(name)));
    emit statusMessage(tr("Marked a grommet where %1 goes through the %2.").arg(name, names.join(u", ")));
}

void VehicleView::markGrommet(const QString &segmentId, const QString &panelId)
{
    const LayoutSegment *segment = m_document->model()->find<LayoutSegment>(segmentId);
    const vehicle::Package *p = package();
    if (!segment || !p)
        return;
    QString panelName = panelId;
    for (const vehicle::Panel &panel : p->panels) {
        if (panel.id == panelId && !panel.name.isEmpty())
            panelName = panel.name;
    }
    if (segment->grommetPanels.contains(panelId)) {
        emit statusMessage(tr("%1 already has a grommet in the %2.").arg(segmentName(*segment), panelName));
        return;
    }
    LayoutSegment marked = *segment;
    marked.grommetPanels << panelId;
    const QString name = segmentName(*segment); // before the model changes
    m_document->undoStack()->push(
        new UpdateEntityCommand<LayoutSegment>(m_document->model(), marked, tr("Grommet %1").arg(name)));
    emit statusMessage(tr("Marked a grommet where %1 goes through the %2.").arg(name, panelName));
}

void VehicleView::addComponent()
{
    HarnessModel *model = m_document->model();
    Component fresh;
    fresh.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    // Selected connectors that are on no component yet start as its ports.
    if (m_selection) {
        for (const Connector &c : model->harness().connectors) {
            if (m_selection->selection().connectors.contains(c.id) && !componentHolding(c.id)) {
                ComponentPort port;
                port.id = QStringLiteral("port%1").arg(fresh.ports.size() + 1);
                port.name = c.label;
                port.connectorId = c.id;
                fresh.ports.push_back(port);
            }
        }
    }
    ComponentDialog dialog(model->harness(), model->library(), fresh, this);
    connect(&dialog, &ComponentDialog::saveToLibraryRequested, this, &VehicleView::saveComponentPart);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const Component added = dialog.component();
    std::vector<Component> components = model->harness().components;
    components.push_back(added);
    m_document->undoStack()->push(new SetComponentsCommand(model, components, tr("Add component %1").arg(added.name)));
    if (m_selection) {
        Selection s;
        s.components = {added.id};
        m_selection->setSelection(s);
    }
    emit statusMessage(tr("Added %1. Choose Place and click where it goes.").arg(added.name));
}

void VehicleView::editComponent()
{
    const Component *component = selectedComponent();
    if (!component) {
        emit statusMessage(tr("Select a component (in the list or the view)."));
        return;
    }
    ComponentDialog dialog(m_document->model()->harness(), m_document->model()->library(), *component, this);
    connect(&dialog, &ComponentDialog::saveToLibraryRequested, this, &VehicleView::saveComponentPart);
    if (dialog.exec() != QDialog::Accepted)
        return;
    Component edited = dialog.component();
    if (edited == *component)
        return;
    if (edited.vehiclePos) { // keep its bottom on the surface it mounts on
        vehicle::Vec3 axes[3];
        calc::componentAxes(edited.up, edited.turnDeg, axes);
        const double rise = (edited.sizeMm.z - component->sizeMm.z) / 2;
        edited.vehiclePos = tidy({edited.vehiclePos->x + axes[2].x * rise, edited.vehiclePos->y + axes[2].y * rise,
                                  edited.vehiclePos->z + axes[2].z * rise});
    }
    pushArranged(componentCommand(edited, tr("Edit component %1").arg(edited.name)));
}

void VehicleView::saveComponentPart(const ComponentPart &part)
{
    HarnessModel *model = m_document->model();
    Library user = model->userLibrary();
    auto it = std::find_if(user.componentParts.begin(), user.componentParts.end(),
                           [&](const ComponentPart &p) { return p.partNumber == part.partNumber; });
    const bool replaced = it != user.componentParts.end();
    if (replaced)
        *it = part;
    else
        user.componentParts.push_back(part);
    QString error;
    if (!libraryStore::saveUserLibrary(user, &error)) {
        emit statusMessage(tr("Could not save %1 to the library: %2").arg(part.partNumber, error));
        return;
    }
    model->setUserLibrary(user);
    emit statusMessage(replaced ? tr("Updated %1 in the parts library.").arg(part.partNumber)
                                : tr("Saved %1 to the parts library.").arg(part.partNumber));
}

void VehicleView::turnComponent()
{
    const Component *component = selectedComponent();
    if (!component) {
        emit statusMessage(tr("Select a component (in the list or the view)."));
        return;
    }
    Component turned = *component;
    turned.turnDeg = std::fmod(turned.turnDeg + 90, 360);
    turned.vehicleEstimated = false; // set by hand
    pushArranged(componentCommand(turned, tr("Turn %1").arg(turned.name)));
}

void VehicleView::removeComponent()
{
    const Component *component = selectedComponent();
    if (!component) {
        emit statusMessage(tr("Select a component (in the list or the view)."));
        return;
    }
    const QString name = component->name;
    std::vector<Component> components = m_document->model()->harness().components;
    std::erase_if(components, [&](const Component &c) { return c.id == component->id; });
    m_document->undoStack()->push(
        new SetComponentsCommand(m_document->model(), components, tr("Remove component %1").arg(name)));
    emit statusMessage(tr("Removed %1; its connectors stay where they are.").arg(name));
}

QMenu *VehicleView::contextMenuFor(const QPointF &pos)
{
    auto *menu = new QMenu(this);
    const Harness &h = m_document->model()->harness();
    auto select = [this](Selection s) {
        if (m_selection)
            m_selection->setSelection(s);
    };
    Selection s;
    if (const auto crossing = crossingAt(pos)) {
        const auto [segmentId, panelId] = *crossing;
        s.layoutSegments = {segmentId};
        select(s);
        QString panelName = panelId;
        for (const vehicle::Panel &panel : package()->panels) {
            if (panel.id == panelId && !panel.name.isEmpty())
                panelName = panel.name;
        }
        menu->addAction(tr("Insert Bulkhead at the %1...").arg(panelName), this,
                        [this, segmentId, panelId] { emit insertBulkheadRequested(segmentId, panelId); });
        menu->addAction(tr("Grommet at the %1").arg(panelName), this,
                        [this, segmentId, panelId] { markGrommet(segmentId, panelId); });
        menu->addSeparator();
        menu->addAction(tr("Clear Route"), this, &VehicleView::clearSelected);
    } else if (const QString node = layoutNodeAt(pos); !node.isEmpty()) {
        s.layoutNodes = {node};
        select(s);
        menu->addAction(tr("Take Out of the Vehicle"), this, &VehicleView::clearSelected);
    } else if (const QString segment = layoutSegmentAt(pos); !segment.isEmpty()) {
        s.layoutSegments = {segment};
        select(s);
        menu->addAction(tr("Insert Bulkhead..."), this, [this, segment] { emit insertBulkheadRequested(segment, {}); });
        menu->addAction(tr("Grommet Wherever It Goes Through a Panel"), this, &VehicleView::markGrommets);
        menu->addAction(tr("Clear Route"), this, &VehicleView::clearSelected);
    } else if (const QString component = componentAt(pos); !component.isEmpty()) {
        s.components = {component};
        select(s);
        menu->addAction(tr("Edit Component..."), this, &VehicleView::editComponent);
        menu->addAction(tr("Turn 90°"), this, &VehicleView::turnComponent);
        menu->addAction(tr("Take Out of the Vehicle"), this, &VehicleView::clearSelected);
        menu->addAction(tr("Remove Component"), this, &VehicleView::removeComponent);
    }
    if (!menu->isEmpty())
        menu->addSeparator();
    menu->addAction(tr("Add Component..."), this, &VehicleView::addComponent);
    Q_UNUSED(h);
    return menu;
}

void VehicleView::scheduleListRefresh()
{
    if (m_listPending)
        return;
    m_listPending = true;
    QTimer::singleShot(0, this, &VehicleView::refreshLists);
}

void VehicleView::refreshLists()
{
    m_listPending = false;
    m_syncingLists = true;
    const Harness &h = m_document->model()->harness();
    m_componentList->clear();
    m_unplaced->clear();
    auto add = [](QListWidget *list, const QString &text, const QString &key, const QString &tip = {}) {
        auto *item = new QListWidgetItem(text, list);
        item->setData(Qt::UserRole, key);
        item->setToolTip(tip);
    };
    for (const Component &c : h.components) {
        QString text = !c.vehiclePos ? tr("%1 (not placed)").arg(c.name)
                       : c.vehicleEstimated ? tr("%1 (estimated spot)").arg(c.name) : c.name;
        if (!c.sizeConfirmed)
            text += tr(" [VERIFY]");
        add(m_componentList, text, u"c:"_s + c.id,
            c.sizeSource.isEmpty() ? tr("Size: no source given") : tr("Size from: %1").arg(c.sizeSource));
    }
    int count = 0;
    for (const Component &c : h.components) {
        if (!c.vehiclePos) {
            add(m_unplaced, tr("%1 (component)").arg(c.name), u"c:"_s + c.id);
            ++count;
        }
    }
    // Then the layout points: connectors, splices, leads, branch points, by name.
    std::vector<std::pair<int, std::pair<QString, QString>>> points;
    for (const LayoutNode &n : h.layoutNodes) {
        if (n.vehiclePos || componentHolding(n.refId))
            continue;
        const int order = n.type == LayoutNodeType::Connector ? 0
                          : n.type == LayoutNodeType::Splice  ? 1
                          : n.type == LayoutNodeType::Branch  ? 3
                                                              : 2;
        points.push_back({order, {nodeName(n), n.id}});
    }
    std::stable_sort(points.begin(), points.end(), [](const auto &a, const auto &b) {
        return a.first != b.first ? a.first < b.first : a.second.first.localeAwareCompare(b.second.first) < 0;
    });
    for (const auto &[order, item] : points)
        add(m_unplaced, item.first, u"n:"_s + item.second);
    count += int(points.size());
    int estimated = 0;
    for (const LayoutNode &n : h.layoutNodes)
        estimated += n.vehicleEstimated && n.vehiclePos ? 1 : 0;
    for (const Component &c : h.components)
        estimated += c.vehicleEstimated && c.vehiclePos ? 1 : 0;
    const QString estimates =
        estimated ? tr(" %n at first-estimate spots: place them by hand or confirm them.", nullptr, estimated) : QString();
    m_unplacedTitle->setText(count ? tr("Not in the vehicle yet (%1).").arg(count) + estimates
                                   : tr("Everything is in the vehicle.") + estimates);
    m_unplacedTitle->setWordWrap(true);
    m_syncingLists = false;
    syncListsToSelection();
}

QString VehicleView::selectionKey() const
{
    if (const Component *c = selectedComponent())
        return u"c:"_s + c->id;
    QString why;
    if (const LayoutNode *n = selectedNode(&why))
        return u"n:"_s + n->id;
    return {};
}

void VehicleView::syncListsToSelection()
{
    if (m_syncingLists)
        return;
    const QString key = selectionKey();
    for (QListWidget *list : {m_componentList, m_unplaced}) {
        QListWidgetItem *match = nullptr;
        for (int i = 0; i < list->count() && !key.isEmpty(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() == key)
                match = list->item(i);
        }
        const QSignalBlocker block(list);
        if (match) {
            list->setCurrentItem(match);
            list->scrollToItem(match);
        } else {
            list->clearSelection();
            list->setCurrentItem(nullptr);
        }
    }
}

void VehicleView::selectListItem(QListWidgetItem *item)
{
    if (item)
        selectKey(item->data(Qt::UserRole).toString());
}

QString VehicleView::unplacedAfter(const QString &key) const
{
    for (int i = 0; i < m_unplaced->count(); ++i) {
        if (m_unplaced->item(i)->data(Qt::UserRole).toString() != key)
            continue;
        if (i + 1 < m_unplaced->count())
            return m_unplaced->item(i + 1)->data(Qt::UserRole).toString();
        return i > 0 ? m_unplaced->item(0)->data(Qt::UserRole).toString() : QString();
    }
    return {}; // it was not waiting to go in: nothing to move on to
}

void VehicleView::selectKey(const QString &key)
{
    if (!m_selection)
        return;
    HarnessModel *model = m_document->model();
    Selection s;
    const QString id = key.mid(2);
    if (key.startsWith(u"c:")) {
        s.components = {id};
    } else if (const LayoutNode *n = model->find<LayoutNode>(id)) {
        s.layoutNodes = {id};
        if (model->find<Connector>(n->refId))
            s.connectors = {n->refId};
        else if (model->find<Splice>(n->refId))
            s.splices = {n->refId};
        else if (model->find<FreeEnd>(n->refId))
            s.freeEnds = {n->refId};
    }
    m_selection->setSelection(s);
}

void VehicleView::routeAlongPanels()
{
    const vehicle::Package *p = package();
    if (!p) {
        emit statusMessage(tr("Choose the vehicle first."));
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    AutoRouteReport report;
    auto command = autoRouteSegments(m_document->model(), *p,
                                     m_selection ? m_selection->selection().layoutSegments : QSet<QString>{}, &report);
    QApplication::restoreOverrideCursor();
    if (command)
        m_document->undoStack()->push(command.release());
    QString text = report.routed ? tr("Routed %n segment(s) along the panels.", nullptr, report.routed)
                                 : tr("No segment was routed.");
    if (report.unplaced)
        text += QLatin1Char(' ') + tr("%n segment(s) need both ends placed first.", nullptr, report.unplaced);
    if (!report.problems.isEmpty())
        text += QLatin1Char(' ') + report.problems.join(QLatin1Char(' '));
    emit statusMessage(text);
}

void VehicleView::suggestMounts()
{
    const vehicle::Package *p = package();
    if (!p) {
        emit statusMessage(tr("Choose the vehicle first."));
        return;
    }
    const auto spacing = m_document->model()->harness().settings.maxSupportSpacingMm;
    if (!spacing) {
        emit statusMessage(tr("Set the maximum spacing between supports in the harness settings first."));
        return;
    }
    MountReport report;
    auto command = tbh::app::suggestMounts(m_document->model(), *p,
                                           m_selection ? m_selection->selection().layoutSegments : QSet<QString>{},
                                           *spacing, &report);
    if (command)
        m_document->undoStack()->push(command.release());
    QString text = report.added ? tr("Added %n mount(s).", nullptr, report.added)
                                : tr("Every routed segment is supported within the spacing.");
    if (!report.unsupported.isEmpty())
        text += QLatin1Char(' ') + tr("Nothing to fix a mount to on part of: %1.").arg(report.unsupported.join(u", "_s));
    emit statusMessage(text);
}

void VehicleView::lengthsFromRoutes()
{
    HarnessModel *model = m_document->model();
    const Harness &h = model->harness();
    const QSet<QString> chosen = m_selection ? m_selection->selection().layoutSegments : QSet<QString>{};
    std::vector<LayoutSegment> changed;
    int routed = 0;
    for (const LayoutSegment &s : h.layoutSegments) {
        if (!chosen.isEmpty() && !chosen.contains(s.id))
            continue;
        const auto length = calc::segmentLength3dMm(h, s);
        if (!length)
            continue;
        ++routed;
        const double mm = std::round(*length);
        if (std::abs(mm - s.lengthMm) < 0.5)
            continue;
        LayoutSegment updated = s;
        updated.lengthMm = mm;
        changed.push_back(updated);
    }
    if (routed == 0) {
        emit statusMessage(chosen.isEmpty() ? tr("No segment has both its ends placed in the vehicle yet.")
                                            : tr("The selected segments do not have both ends placed in the vehicle."));
        return;
    }
    if (changed.empty()) {
        emit statusMessage(tr("The segment lengths already match their routes."));
        return;
    }
    auto *macro = new QUndoCommand(tr("Set lengths from the vehicle routes"));
    for (const LayoutSegment &s : changed)
        new UpdateEntityCommand<LayoutSegment>(model, s, {}, macro);
    m_document->undoStack()->push(macro);
    emit statusMessage(tr("Set the length of %n segment(s) from their routes in the vehicle.", nullptr,
                          int(changed.size())));
}

void VehicleView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QRect area = canvasRect();
    painter.drawImage(area.topLeft(), render(area.size()));
}

void VehicleView::mousePressEvent(QMouseEvent *event)
{
    m_lastMouse = event->position().toPoint();
    m_pressPos = m_lastMouse;
    m_dragged = false;
    m_panning = event->button() != Qt::LeftButton || (event->modifiers() & Qt::ShiftModifier);
    m_handle = {};
    m_dragTo.reset();
    if (m_tool == Tool::Select && !m_panning && canvasRect().contains(m_pressPos))
        m_handle = routeHandleAt(QPointF(m_pressPos - canvasRect().topLeft()));
    event->accept();
}

void VehicleView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton)))
        return;
    if (!m_dragged && (event->position().toPoint() - m_pressPos).manhattanLength() <= 3)
        return; // a click, so far
    m_dragged = true;
    if (m_handle.valid()) {
        // Dragging a route handle over the body, not turning the view.
        m_dragTo = dragTarget(QPointF(event->position().toPoint() - canvasRect().topLeft()));
        update();
        return;
    }
    const QPoint d = event->position().toPoint() - m_lastMouse;
    m_lastMouse = event->position().toPoint();
    if (m_panning) {
        // Move the target in the view plane by as much as the drag covers there.
        const QVector3D forward(-std::cos(m_pitch) * std::cos(m_yaw), -std::cos(m_pitch) * std::sin(m_yaw),
                                -std::sin(m_pitch));
        const QVector3D right = QVector3D::crossProduct(forward, QVector3D(0, 0, 1)).normalized();
        const QVector3D up = QVector3D::crossProduct(right, forward).normalized();
        const float perPixel = 2 * m_distance * std::tan(kFov / 2 * kPi / 180) / float(std::max(1, canvasRect().height()));
        m_target += (-right * float(d.x()) + up * float(d.y())) * perPixel;
    } else {
        m_yaw -= float(d.x()) * 0.01f;
        m_pitch = std::clamp(m_pitch + float(d.y()) * 0.01f, -kPi / 2 + 0.02f, kPi / 2 - 0.02f);
    }
    update();
}

void VehicleView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_handle.valid() && m_dragged) {
        if (m_dragTo)
            dropRouteHandle();
        m_handle = {};
        m_dragTo.reset();
        m_dragged = false;
        m_panning = false;
        update();
        event->accept();
        return;
    }
    m_handle = {};
    const bool click = !m_dragged && !m_panning && event->button() == Qt::LeftButton;
    const bool menu = !m_dragged && event->button() == Qt::RightButton;
    m_panning = false;
    m_dragged = false;
    if (canvasRect().contains(m_pressPos)) {
        const QPointF pos(m_pressPos - canvasRect().topLeft());
        if (click) {
            clickAt(pos);
        } else if (menu) {
            QMenu *m = contextMenuFor(pos);
            m->setAttribute(Qt::WA_DeleteOnClose);
            m->popup(event->globalPosition().toPoint());
        }
    }
    event->accept();
}

void VehicleView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_tool != Tool::Select) {
        setTool(Tool::Select);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void VehicleView::mouseDoubleClickEvent(QMouseEvent *)
{
    m_dragged = true; // the release that follows is not another click
    fit();
}

void VehicleView::wheelEvent(QWheelEvent *event)
{
    const float steps = float(event->angleDelta().y()) / 120;
    m_distance = std::clamp(m_distance * std::pow(0.88f, steps), 50.0f, 200000.0f);
    update();
    event->accept();
}

} // namespace tbh::app
