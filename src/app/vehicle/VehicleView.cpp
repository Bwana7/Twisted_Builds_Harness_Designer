// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/VehicleView.h"

#include "Document.h"
#include "SelectionModel.h"
#include "calc/VehicleRoute.h"
#include "commands/EntityCommands.h"
#include "commands/HarnessCommands.h"
#include "model/Queries.h"
#include "ui/Format.h"

#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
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
const QColor kPart(70, 110, 160);
const QColor kLoom(214, 120, 30);
const QColor kConnector(190, 40, 150);
const QColor kPoint(30, 30, 30);
const QColor kHarness(46, 158, 72);    // the new harness
const QColor kHarnessNode(20, 100, 40);
const QColor kCrossing(208, 48, 42);   // through a panel with no bulkhead or grommet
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
    const std::pair<QString, Layer> layers[] = {{tr("Body panels"), Body},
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
                                     tr("Click a placed point or a routed segment to select it. Drag to turn the "
                                        "view.")));
    harnessBar->addWidget(toolButton(tr("Place"), Tool::Place,
                                     tr("Click on a body panel, factory component or factory connection to put the "
                                        "selected connector, splice or layout point there.")));
    harnessBar->addWidget(toolButton(tr("Route"), Tool::Route,
                                     tr("Click to add a point the selected segment runs through; it goes where it "
                                        "adds the least length.")));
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
                                        tr("Take the selected point out of the vehicle, or clear the selected "
                                           "segment's route and grommets."),
                                        &VehicleView::clearSelected));
    harnessBar->addWidget(commandButton(tr("Grommet"),
                                        tr("Mark a grommet wherever the selected segment goes through a body panel "
                                           "(for a bulkhead instead, use Arrange > Insert Bulkhead)."),
                                        &VehicleView::markGrommets));
    harnessBar->addWidget(commandButton(tr("Lengths from routes"),
                                        tr("Set the length of each routed segment (the selected ones, else all) to "
                                           "the length of its route in the vehicle."),
                                        &VehicleView::lengthsFromRoutes));
    harnessBar->addStretch();

    m_banner->setObjectName(u"vehicleBanner"_s);
    m_banner->setWordWrap(true);
    m_banner->setContentsMargins(6, 0, 6, 2);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_bar);
    layout->addWidget(m_harnessBar);
    layout->addWidget(m_banner);
    layout->addStretch(1); // the canvas is painted below the bar and banner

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
    connect(model, &HarnessModel::entityAdded, this, qOverload<>(&QWidget::update));
    connect(model, &HarnessModel::entityChanged, this, qOverload<>(&QWidget::update));
    connect(model, &HarnessModel::entityRemoved, this, qOverload<>(&QWidget::update));
    if (m_selection)
        connect(m_selection, &SelectionModel::selectionChanged, this, qOverload<>(&QWidget::update));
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
    const int top = m_banner->geometry().bottom() + 1;
    return QRect(0, top, width(), std::max(1, height() - top));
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
    for (const LayoutNode &n : h.layoutNodes) {
        if (!n.vehiclePos)
            continue;
        const bool selected = selection.layoutNodes.contains(n.id) || selection.connectors.contains(n.refId)
                              || selection.splices.contains(n.refId) || selection.freeEnds.contains(n.refId);
        m_renderer.point(toQt(*n.vehiclePos), selected ? highlight : kHarnessNode, n.type == LayoutNodeType::Branch ? 6 : 9);
    }
    for (const calc::PanelCrossing &c : calc::panelCrossings(h, package))
        m_renderer.point(toQt(c.at), kCrossing, 12);
}

void VehicleView::labelHarness(QPainter &painter)
{
    const Harness &h = m_document->model()->harness();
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
    return tr("branch point");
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

std::optional<vehicle::Vec3> VehicleView::surfaceAt(const QPointF &pos) const
{
    const vehicle::Package *p = package();
    if (!p)
        return std::nullopt;
    const QSize size = canvasRect().size();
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
            return nearest->at;
    }
    const auto [origin, dir] = rayAt(pos);
    double best = std::numeric_limits<double>::max();
    auto consider = [&](double t) {
        if (t > 0 && t < best && keptByCut(origin + dir * float(t)))
            best = t;
    };
    if (m_layers & Body) {
        for (const vehicle::Panel &panel : p->panels) {
            if (const auto t = calc::rayToPanel(*p, panel, toVec(origin), toVec(dir)))
                consider(*t);
        }
    }
    if (m_layers & Parts) {
        for (const vehicle::Part &part : p->parts) {
            // Slab test against the box; its far side counts where the near side is cut away.
            double t0 = -std::numeric_limits<double>::max();
            double t1 = std::numeric_limits<double>::max();
            const QVector3D c = toQt(part.center);
            const QVector3D half = toQt(part.size) / 2;
            bool miss = false;
            for (int axis = 0; axis < 3 && !miss; ++axis) {
                const double o = origin[axis], d = dir[axis];
                const double lo = c[axis] - half[axis], hi = c[axis] + half[axis];
                if (std::abs(d) < 1e-12) {
                    miss = o < lo || o > hi;
                    continue;
                }
                double a = (lo - o) / d, b = (hi - o) / d;
                if (a > b)
                    std::swap(a, b);
                t0 = std::max(t0, a);
                t1 = std::min(t1, b);
                miss = t0 > t1;
            }
            if (miss)
                continue;
            if (t0 > 0 && keptByCut(origin + dir * float(t0)))
                consider(t0);
            else
                consider(t1);
        }
    }
    if (best == std::numeric_limits<double>::max())
        return std::nullopt;
    return toVec(origin + dir * float(std::max(0.0, best - kStandoffMm)));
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
        if (const QString node = layoutNodeAt(pos); !node.isEmpty())
            selection.layoutNodes.insert(node);
        else if (const QString segment = layoutSegmentAt(pos); !segment.isEmpty())
            selection.layoutSegments.insert(segment);
        m_selection->setSelection(selection);
        return !selection.isEmpty();
    }
    if (!package()) {
        emit statusMessage(tr("Choose the vehicle first."));
        return false;
    }
    QString why;
    if (m_tool == Tool::Place) {
        const LayoutNode *node = selectedNode(&why);
        if (!node) {
            emit statusMessage(why);
            return false;
        }
        const auto at = surfaceAt(pos);
        if (!at) {
            emit statusMessage(tr("Click on a body panel, a factory component or a factory connection to place %1.")
                                   .arg(nodeName(*node)));
            return false;
        }
        LayoutNode placed = *node;
        placed.vehiclePos = tidy(*at);
        const QString name = nodeName(*node);
        m_document->undoStack()->push(
            new UpdateEntityCommand<LayoutNode>(model, placed, tr("Place %1 in the vehicle").arg(name)));
        emit statusMessage(tr("Placed %1 at x %2, y %3, z %4 mm.")
                               .arg(name)
                               .arg(placed.vehiclePos->x, 0, 'f', 0)
                               .arg(placed.vehiclePos->y, 0, 'f', 0)
                               .arg(placed.vehiclePos->z, 0, 'f', 0));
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
    QString why;
    if (const LayoutSegment *segment = selectedSegment(&why)) {
        if (segment->vehiclePath.empty() && segment->grommetPanels.isEmpty()) {
            emit statusMessage(tr("%1 has no route points or grommets to clear.").arg(segmentName(*segment)));
            return;
        }
        LayoutSegment cleared = *segment;
        cleared.vehiclePath.clear();
        cleared.grommetPanels.clear();
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(
            model, cleared, tr("Clear the vehicle route of %1").arg(segmentName(*segment))));
        emit statusMessage(tr("Cleared the route and grommets of %1.").arg(segmentName(*segment)));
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
    LayoutNode cleared = *node;
    cleared.vehiclePos.reset();
    m_document->undoStack()->push(
        new UpdateEntityCommand<LayoutNode>(model, cleared, tr("Take %1 out of the vehicle").arg(nodeName(*node))));
    emit statusMessage(tr("Took %1 out of the vehicle.").arg(nodeName(*node)));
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
    m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(
        m_document->model(), marked, tr("Grommet %1").arg(segmentName(*segment))));
    emit statusMessage(tr("Marked a grommet where %1 goes through the %2.").arg(segmentName(*segment), names.join(u", ")));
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
    event->accept();
}

void VehicleView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton)))
        return;
    if (!m_dragged && (event->position().toPoint() - m_pressPos).manhattanLength() <= 3)
        return; // a click, so far
    m_dragged = true;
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
    const bool click = !m_dragged && !m_panning && event->button() == Qt::LeftButton;
    m_panning = false;
    m_dragged = false;
    if (click && canvasRect().contains(m_pressPos))
        clickAt(QPointF(m_pressPos - canvasRect().topLeft()));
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
