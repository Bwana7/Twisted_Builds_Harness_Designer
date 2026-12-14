// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/BulkheadDialog.h"

#include "calc/VehicleRoute.h"
#include "model/Queries.h"
#include "ui/Format.h"
#include "ui/properties/PanelWidgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QVBoxLayout>

namespace tbh::app {

using namespace Qt::StringLiterals;

namespace {

// The single module of the items at these wire ends, or empty when they have none or several.
QString commonModule(const Harness &h, const std::vector<WireEnd> &ends)
{
    QSet<QString> modules;
    for (const WireEnd &end : ends)
        modules.insert(moduleOfEnd(h, end));
    modules.remove(QString());
    return modules.size() == 1 ? *modules.begin() : QString();
}

} // namespace

BulkheadDialog::BulkheadDialog(HarnessModel *model, const QString &segmentId, const vehicle::Package *package,
                               const QString &preferredPanel, QWidget *parent)
    : QDialog(parent)
    , m_model(model)
    , m_segmentId(segmentId)
    , m_summary(new QLabel(this))
    , m_panel(new QLineEdit(this))
    , m_distance(new QLineEdit(this))
    , m_receptacleSide(new QComboBox(this))
    , m_moduleA(new QComboBox(this))
    , m_moduleB(new QComboBox(this))
    , m_panelMount(new QCheckBox(tr("The receptacle (pin) half mounts through the panel"), this))
    , m_spares(new QSpinBox(this))
    , m_families(new QListWidget(this))
    , m_preview(new QPlainTextEdit(this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
{
    setWindowTitle(tr("Insert Bulkhead"));
    const Harness &h = model->harness();
    const LayoutSegment *segment = model->find<LayoutSegment>(segmentId);
    std::vector<WireEnd> endsA, endsB;
    for (const calc::CrossingWire &c : calc::wiresThroughSegment(h, segmentId)) {
        m_wireIds.push_back(c.wireId);
        const Wire *w = model->find<Wire>(c.wireId);
        (c.endAOnNodeASide ? endsA : endsB).push_back(w->endA);
        (c.endAOnNodeASide ? endsB : endsA).push_back(w->endB);
    }
    m_nameA = segment ? sideName(segment->nodeA, endsA) : QString();
    m_nameB = segment ? sideName(segment->nodeB, endsB) : QString();
    const QString &nameA = m_nameA;
    const QString &nameB = m_nameB;
    const QString segmentName = segment && !segment->label.isEmpty() ? segment->label : tr("(unlabeled)");
    m_summary->setText(tr("%n wire(s) run through segment %1, between %2 and %3. Each is cut at the bulkhead "
                          "and carried across on a mated pair of contacts.",
                          nullptr, int(m_wireIds.size()))
                           .arg(segmentName, nameA, nameB));
    m_summary->setWordWrap(true);

    m_panel->setPlaceholderText(tr("e.g. Firewall"));
    m_panel->setToolTip(tr("The body panel the receptacle mounts through; it is noted on the connector."));
    const Units units = h.info.units;
    auto *distanceRow = new QHBoxLayout;
    distanceRow->addWidget(m_distance, 1);
    distanceRow->addWidget(new QLabel(tr("%1 from %2").arg(unitsSymbol(units), nameA), this));
    m_distance->setAccessibleName(tr("Distance from %1").arg(nameA));
    if (segment && segment->lengthMm > 0) {
        m_distance->setText(formatLength(segment->lengthMm / 2, units, false));
        m_distance->setToolTip(tr("Where along the segment (%1 long) the bulkhead sits.")
                                   .arg(formatLength(segment->lengthMm, units)));
    } else {
        m_distance->setEnabled(false);
        m_distance->setPlaceholderText(tr("the segment has no length yet"));
    }
    // Routed through a panel in the vehicle: the bulkhead goes there by default.
    if (segment && package) {
        const std::vector<calc::PanelCrossing> crossings = calc::segmentCrossings(h, *segment, *package);
        const auto length3d = calc::segmentLength3dMm(h, *segment);
        if (!crossings.empty() && length3d && *length3d > 0) {
            auto preferred = std::find_if(crossings.begin(), crossings.end(),
                                          [&](const calc::PanelCrossing &x) { return x.panelId == preferredPanel; });
            const calc::PanelCrossing &c = preferred != crossings.end() ? *preferred : crossings.front();
            m_vehicleAlongMm = c.alongMm;
            QString panelName = c.panelId;
            for (const vehicle::Panel &p : package->panels) {
                if (p.id == c.panelId && !p.name.isEmpty())
                    panelName = p.name;
            }
            m_panel->setText(panelName);
            if (m_distance->isEnabled()) {
                m_vehicleDistanceText = formatLength(c.alongMm / *length3d * segment->lengthMm, units, false);
                m_distance->setText(m_vehicleDistanceText);
            }
            m_distance->setToolTip(tr("Where the segment's route in the vehicle goes through the %1. Change it to put "
                                      "the bulkhead elsewhere along the segment.")
                                       .arg(panelName));
        }
    }
    m_receptacleSide->addItem(tr("Toward %1").arg(nameA), true);
    m_receptacleSide->addItem(tr("Toward %1").arg(nameB), false);
    m_receptacleSide->setToolTip(tr("Which side the panel-mount receptacle (pins) faces. Pins left exposed when "
                                    "unplugged should not be on the side that feeds power."));
    fillModuleCombo(m_moduleA, h, commonModule(h, endsA));
    fillModuleCombo(m_moduleB, h, commonModule(h, endsB));
    m_moduleA->setAccessibleName(tr("Module toward %1").arg(nameA));
    m_moduleB->setAccessibleName(tr("Module toward %1").arg(nameB));
    m_panelMount->setChecked(true);
    m_spares->setRange(0, 20);
    m_spares->setValue(1);
    m_spares->setAccessibleName(tr("Spare cavities"));
    m_spares->setToolTip(tr("Empty cavities each housing keeps, fitted with a cavity plug."));

    QStringList families;
    for (const ConnectorPart &p : model->library().connectorParts) {
        if (p.gender == Gender::Male && !p.contactSize.isEmpty() && !p.matingPart.isEmpty() && !families.contains(p.family))
            families << p.family;
    }
    for (const QString &f : families) {
        auto *item = new QListWidgetItem(f.isEmpty() ? tr("(no family)") : f, m_families);
        item->setData(Qt::UserRole, f);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    m_families->setAccessibleName(tr("Connector families to choose from"));
    m_families->setMaximumHeight(90);

    m_preview->setReadOnly(true);
    m_preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_preview->setAccessibleName(tr("Bulkhead preview"));
    m_preview->setMinimumSize(640, 260);
    m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);

    auto *form = new QFormLayout;
    form->addRow(tr("&Panel:"), m_panel);
    auto *positionLabel = new QLabel(tr("P&osition:"), this); // a row holding a layout gets no buddy
    positionLabel->setBuddy(m_distance);
    form->addRow(positionLabel, distanceRow);
    form->addRow(tr("&Receptacle faces:"), m_receptacleSide);
    form->addRow(tr("Module toward %1:").arg(nameA), m_moduleA);
    form->addRow(tr("Module toward %1:").arg(nameB), m_moduleB);
    form->addRow(QString(), m_panelMount);
    form->addRow(tr("&Spare cavities:"), m_spares);
    form->addRow(tr("&Families:"), m_families);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_summary);
    layout->addLayout(form);
    layout->addWidget(m_preview, 1);
    layout->addWidget(m_buttons);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Insert"));
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_panelMount, &QCheckBox::toggled, this, &BulkheadDialog::replan);
    connect(m_spares, &QSpinBox::valueChanged, this, &BulkheadDialog::replan);
    connect(m_families, &QListWidget::itemChanged, this, &BulkheadDialog::replan);
    connect(m_receptacleSide, &QComboBox::currentIndexChanged, this, &BulkheadDialog::replan);
    replan();
}

QString BulkheadDialog::sideName(const QString &nodeId, const std::vector<WireEnd> &ends) const
{
    const Harness &h = m_model->harness();
    const LayoutNode *node = m_model->find<LayoutNode>(nodeId);
    if (node && !node->refId.isEmpty()) {
        if (const Connector *c = m_model->find<Connector>(node->refId))
            return c->label;
        if (const Splice *s = m_model->find<Splice>(node->refId); s && !s->label.isEmpty())
            return s->label;
        if (const FreeEnd *f = findFreeEnd(h, node->refId))
            return describeFreeEnd(*f);
    }
    // A branch point: name the side by what the wires reach there.
    QStringList labels;
    for (const WireEnd &end : ends) {
        QString label;
        if (const auto *pin = std::get_if<PinRef>(&end)) {
            if (const Connector *c = m_model->find<Connector>(pin->connectorId))
                label = c->label;
        } else if (const auto *splice = std::get_if<SpliceRef>(&end)) {
            if (const Splice *s = m_model->find<Splice>(splice->spliceId))
                label = s->label;
        } else if (const FreeEnd *f = findFreeEnd(h, std::get<FreeEndRef>(end).freeEndId)) {
            label = f->label.isEmpty() ? describeFreeEnd(*f) : f->label;
        }
        if (!label.isEmpty() && !labels.contains(label))
            labels << label;
    }
    if (labels.isEmpty())
        return tr("the branch point");
    if (labels.size() > 2)
        return tr("the %1, %2... side").arg(labels[0], labels[1]);
    return tr("the %1 side").arg(labels.join(u", "_s));
}

BulkheadPlacement BulkheadDialog::placement() const
{
    BulkheadPlacement p;
    p.segmentId = m_segmentId;
    p.panel = m_panel->text().trimmed();
    p.receptacleOnNodeASide = m_receptacleSide->currentData().toBool();
    p.moduleA = m_moduleA->currentData().toString();
    p.moduleB = m_moduleB->currentData().toString();
    if (m_distance->isEnabled() && !m_distance->text().trimmed().isEmpty())
        p.distanceFromAMm = unitsToMm(QLocale().toDouble(m_distance->text()), m_model->harness().info.units);
    if (m_vehicleAlongMm && (!m_distance->isEnabled() || m_distance->text() == m_vehicleDistanceText))
        p.vehicleAlongMm = m_vehicleAlongMm;
    return p;
}

void BulkheadDialog::replan()
{
    calc::BulkheadOptions options;
    options.panelMountReceptacle = m_panelMount->isChecked();
    options.spares = m_spares->value();
    for (int i = 0; i < m_families->count(); ++i) {
        if (m_families->item(i)->checkState() == Qt::Checked)
            options.families << m_families->item(i)->data(Qt::UserRole).toString();
    }
    if (options.families.isEmpty())
        options.families << u"\x01"_s; // none chosen: matches no family
    const Harness &h = m_model->harness();
    m_plan = calc::planBulkhead(h, m_model->library(), m_wireIds, options);

    const bool receptacleOnA = m_receptacleSide->currentData().toBool();
    QStringList lines;
    // Why Insert is off comes first, where it is seen.
    for (const QString &problem : m_plan.problems)
        lines << tr("Cannot insert: %1").arg(problem);
    if (!m_plan.problems.isEmpty())
        lines << QString();
    for (size_t k = 0; k < m_plan.housings.size(); ++k) {
        const calc::BulkheadHousing &bh = m_plan.housings[k];
        const QString base = nextBulkheadLabel(h, int(k));
        lines << tr("%1-J  %2 %3%4  mates  %1-P  %5   (receptacle toward %6)")
                     .arg(base, bh.receptacle.partNumber, bh.receptacle.family,
                          bh.receptacle.panelMount ? tr(", panel mount") : QString(), bh.plug.partNumber,
                          receptacleOnA ? m_nameA : m_nameB);
        lines << tr("  Cav  Wire                           Size      Current  Pin / socket");
        for (const QString &cavity : bh.receptacle.cavityLabels) {
            const auto it = std::find_if(bh.cavities.begin(), bh.cavities.end(),
                                         [&](const calc::BulkheadCavity &c) { return c.cavity == cavity; });
            if (it == bh.cavities.end()) {
                lines << tr("  %1  spare%2").arg(cavity.leftJustified(3),
                                                  bh.receptacle.plugs.isEmpty()
                                                      ? QString()
                                                      : tr(" (cavity plug %1)").arg(bh.receptacle.plugs.front()));
                continue;
            }
            const Wire *w = m_model->find<Wire>(it->wireId);
            const QString current = w->currentA ? QLocale().toString(*w->currentA, 'g', 4) + u" A"_s : tr("-");
            auto contact = [&](const ConnectorPart &half, const QString &terminal) {
                return half.studThread.isEmpty() ? terminal : tr("ring lug on %1 stud").arg(half.studThread);
            };
            lines << u"  %1  %2 %3 %4 %5 / %6"_s.arg(cavity.leftJustified(3), describeWire(h, *w).left(30).leftJustified(30),
                                                    gaugeText(w->gauge).leftJustified(9), current.leftJustified(8),
                                                    contact(bh.receptacle, it->pinTerminal),
                                                    contact(bh.plug, it->socketTerminal));
        }
        lines << QString();
    }
    for (const QString &note : m_plan.notes)
        lines << tr("Note: %1").arg(note);
    m_preview->setPlainText(lines.join(u'\n'));
    QPushButton *insert = m_buttons->button(QDialogButtonBox::Ok);
    insert->setEnabled(m_plan.usable());
    insert->setToolTip(m_plan.usable()            ? QString()
                       : m_plan.problems.isEmpty() ? tr("No housing could be planned.")
                                                   : tr("Cannot insert: %1").arg(m_plan.problems.front()));
}

} // namespace tbh::app
