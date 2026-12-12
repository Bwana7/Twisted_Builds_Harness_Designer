// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/VehicleView.h"

#include "Document.h"
#include "commands/HarnessCommands.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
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

const QColor kBody(176, 186, 196);
const QColor kPart(70, 110, 160);
const QColor kLoom(214, 120, 30);
const QColor kConnector(190, 40, 150);
const QColor kPoint(30, 30, 30);

} // namespace

VehicleView::VehicleView(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_vehicle(new QComboBox(this))
    , m_section(new QComboBox(this))
    , m_sectionAt(new QSlider(Qt::Horizontal, this))
    , m_seeThrough(new QCheckBox(tr("See-through body"), this))
    , m_show(new QToolButton(this))
    , m_banner(new QLabel(this))
    , m_bar(new QWidget(this))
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
                                                {tr("Reference points"), Points}};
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
    m_banner->setObjectName(u"vehicleBanner"_s);
    m_banner->setWordWrap(true);
    m_banner->setContentsMargins(6, 0, 6, 2);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_bar);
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
    reloadPackages();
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

QImage VehicleView::render(const QSize &size)
{
    const QColor background = palette().color(QPalette::Base);
    const QVector3D dir(std::cos(m_pitch) * std::cos(m_yaw), std::cos(m_pitch) * std::sin(m_yaw), std::sin(m_pitch));
    const QVector3D eye = m_target + dir * m_distance;
    QMatrix4x4 projection, view;
    projection.perspective(kFov, float(size.width()) / float(std::max(1, size.height())), m_distance * 0.01f,
                           m_distance * 10);
    view.lookAt(eye, m_target, QVector3D(0, 0, 1));
    m_renderer.begin(size, projection * view, eye, background);
    const vehicle::Package *p = package();
    if (!p)
        return m_renderer.finish();

    const auto [lo, hi] = p->bounds();
    const Section section = Section(m_section->currentData().toInt());
    if (section != Section::None) {
        const float t = float(m_sectionAt->value()) / 1000;
        const int axis = section == Section::Across ? 0 : section == Section::Lengthwise ? 1 : 2;
        const float at = toQt(lo)[axis] + t * (toQt(hi)[axis] - toQt(lo)[axis]);
        QVector3D n;
        n[axis] = 1;
        m_renderer.setSection(QVector4D(n, -at)); // keep x (or y, z) <= at
    }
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
    return image;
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
    m_panning = event->button() != Qt::LeftButton || (event->modifiers() & Qt::ShiftModifier);
    event->accept();
}

void VehicleView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton)))
        return;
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
    m_panning = false;
    event->accept();
}

void VehicleView::mouseDoubleClickEvent(QMouseEvent *)
{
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
