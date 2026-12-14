// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/properties/LayoutPanels.h"

#include "Document.h"
#include "calc/Bundle.h"
#include "calc/VehicleRoute.h"
#include "calc/WireLength.h"
#include "commands/EditOps.h"
#include "commands/EntityCommands.h"
#include "model/Queries.h"
#include "ui/Format.h"
#include "ui/properties/PanelWidgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QGroupBox>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QLocale>
#include <QVBoxLayout>

#include <algorithm>

namespace tbh::app {

// ---- SegmentPanel -------------------------------------------------------------------

SegmentPanel::SegmentPanel(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_length(new QLineEdit(this))
    , m_units(new QLabel(this))
    , m_locked(new QCheckBox(tr("&Measured on the car (locks it)"), this))
    , m_lengthNote(new QLabel(this))
    , m_label(new QLineEdit(this))
    , m_wireCount(new QLabel(this))
    , m_wires(new QListWidget(this))
    , m_bundle(new QLabel(this))
    , m_bundleNote(new QLabel(this))
    , m_family(new QComboBox(this))
    , m_size(new QComboBox(this))
    , m_fit(new QLabel(this))
    , m_recommendation(new QLabel(this))
    , m_useRecommended(new QPushButton(tr("Use"), this))
    , m_addOnSleeving(new QCheckBox(tr("&Added in this build (count in BOM)"), this))
{
    m_length->setPlaceholderText(tr("enter the branch length"));
    m_length->setToolTip(tr("Measured branch length. The drawing is not to scale; this value is used "
                            "for wire lengths."));
    m_label->setPlaceholderText(tr("optional, e.g. Trunk"));
    m_length->setAccessibleName(tr("Segment length"));
    m_wires->setAccessibleName(tr("Wires through this segment"));
    m_family->setAccessibleName(tr("Sleeving type"));
    m_size->setAccessibleName(tr("Sleeving size"));
    auto *lengthRow = new QHBoxLayout;
    lengthRow->addWidget(m_length, 1);
    lengthRow->addWidget(m_units);
    m_locked->setToolTip(tr("A length measured on the car stands even when the segment is routed in the "
                            "Vehicle view; otherwise a routed segment takes its route's length."));
    m_lengthNote->setWordWrap(true);
    auto *form = new QFormLayout;
    form->addRow(tr("Length:"), lengthRow);
    form->addRow(m_locked);
    form->addRow(m_lengthNote);
    form->addRow(tr("&Label:"), m_label);
    QFont bold = m_bundle->font();
    bold.setBold(true);
    m_bundle->setFont(bold);
    for (QLabel *label : {m_bundleNote, m_fit, m_recommendation})
        label->setWordWrap(true);
    m_bundle->setToolTip(tr("Bundle diameter D = sqrt(sum of wire OD\u00b2 / packing factor)."));
    form->addRow(tr("Bundle:"), m_bundle);
    form->addRow(m_bundleNote);

    auto *sleeving = new QGroupBox(tr("Sleeving"), this);
    auto *sleevingForm = new QFormLayout(sleeving);
    sleevingForm->addRow(tr("Type:"), m_family);
    sleevingForm->addRow(tr("Size:"), m_size);
    sleevingForm->addRow(m_fit);
    sleevingForm->addRow(m_recommendation);
    auto *useRow = new QHBoxLayout;
    useRow->addStretch();
    useRow->addWidget(m_useRecommended);
    sleevingForm->addRow(useRow);
    m_useRecommended->setText(tr("Use Recommended Size"));
    m_addOnSleeving->setToolTip(tr("This segment carries only factory wires, so its sleeving is taken to be the "
                                   "factory harness's own and is left out of the BOM. Check this when the "
                                   "build adds it, e.g. over a cut and splice into the factory harness."));
    sleevingForm->addRow(m_addOnSleeving);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(sleeving);
    layout->addWidget(m_wireCount);
    layout->addWidget(m_wires, 1);

    connect(m_family, &QComboBox::activated, this, [this] {
        m_familyChoice = m_family->currentData().toString();
        if (m_familyChoice->isEmpty())
            assignSleeving({}); // "None" removes the sleeving
        refresh();
    });
    connect(m_size, &QComboBox::activated, this, [this] {
        const QString id = m_size->currentData().toString();
        if (!id.isEmpty())
            assignSleeving(id);
    });
    connect(m_useRecommended, &QPushButton::clicked, this, [this] { assignSleeving(m_recommendedId); });
    connect(m_addOnSleeving, &QCheckBox::toggled, this, [this](bool checked) {
        HarnessModel *model = m_document->model();
        const LayoutSegment *current = model->find<LayoutSegment>(m_id);
        if (!current || current->addOnSleeving == checked)
            return;
        LayoutSegment updated = *current;
        updated.addOnSleeving = checked;
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(
            model, updated, checked ? tr("Count sleeving in BOM") : tr("Leave sleeving out of BOM")));
    });
    connect(m_length, &QLineEdit::editingFinished, this, &SegmentPanel::commit);
    connect(m_locked, &QCheckBox::toggled, this, [this](bool checked) {
        HarnessModel *model = m_document->model();
        const LayoutSegment *current = model->find<LayoutSegment>(m_id);
        if (!current || current->lengthLocked == checked)
            return;
        LayoutSegment updated = *current;
        if (checked) // keep what the segment counts now as the measured value
            updated.lengthMm = calc::segmentLengthMm(model->harness(), *current);
        updated.lengthLocked = checked;
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(
            model, updated, checked ? tr("Lock segment length") : tr("Unlock segment length")));
    });
    connect(m_label, &QLineEdit::editingFinished, this, &SegmentPanel::commit);
    HarnessModel *model = document->model();
    // Wire usage depends on the whole graph; refresh on any change while visible.
    for (auto signal : {&HarnessModel::entityAdded, &HarnessModel::entityChanged, &HarnessModel::entityRemoved})
        connect(model, signal, this, [this] {
            if (isVisible())
                refresh();
        });
    connect(model, &HarnessModel::infoChanged, this, &SegmentPanel::refresh);
    connect(model, &HarnessModel::settingsChanged, this, &SegmentPanel::refresh);
    connect(model, &HarnessModel::libraryChanged, this, &SegmentPanel::refresh);
}

void SegmentPanel::assignSleeving(const QString &sleevingId)
{
    HarnessModel *model = m_document->model();
    const LayoutSegment *current = model->find<LayoutSegment>(m_id);
    if (!current || current->sleevingId == sleevingId)
        return;
    LayoutSegment updated = *current;
    updated.sleevingId = sleevingId;
    m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(
        model, updated, sleevingId.isEmpty() ? tr("Remove sleeving") : tr("Assign sleeving")));
}

void SegmentPanel::setSegment(const QString &id)
{
    if (id != m_id)
        m_familyChoice.reset();
    m_id = id;
    refresh();
}

void SegmentPanel::refresh()
{
    const Harness &h = m_document->model()->harness();
    const LayoutSegment *s = m_document->model()->find<LayoutSegment>(m_id);
    if (!s)
        return;
    const QSignalBlocker b1(m_length), b2(m_label), bLock(m_locked);
    const double counted = calc::segmentLengthMm(h, *s);
    m_length->setText(counted > 0 ? formatLength(counted, h.info.units, false) : QString());
    m_locked->setChecked(s->lengthLocked);
    const auto routed = calc::segmentLength3dMm(h, *s);
    switch (calc::segmentLengthSource(h, *s)) {
    case calc::LengthSource::Route:
        m_lengthNote->setText(tr("From the vehicle route. A length typed here counts as measured on the car "
                                 "and is locked."));
        break;
    case calc::LengthSource::Measured:
        m_lengthNote->setText(routed ? tr("Measured on the car; the vehicle route is %1.")
                                           .arg(formatLength(*routed, h.info.units))
                                     : tr("Measured on the car."));
        break;
    case calc::LengthSource::Entered:
        m_lengthNote->setText(tr("Entered. Place both ends in the Vehicle view to take the route's length."));
        break;
    }
    m_units->setText(unitsSymbol(h.info.units));
    m_label->setText(s->label);
    const auto allUsage = calc::wiresBySegment(h, calc::LayoutGraph(h));
    const auto usage = allUsage.value(m_id);
    {
        const QSignalBlocker b3(m_addOnSleeving);
        m_addOnSleeving->setChecked(s->addOnSleeving);
        m_addOnSleeving->setVisible(calc::factoryOnlyParts(h, allUsage).segmentIds.contains(m_id));
    }
    m_wireCount->setText(tr("%n wire(s) pass through this segment:", nullptr, int(usage.size())));
    m_wires->clear();
    for (const QString &wireId : usage) {
        if (const Wire *w = m_document->model()->find<Wire>(wireId))
            m_wires->addItem(describeWire(h, *w));
    }

    // Bundle diameter (plan 8.2).
    const Library &library = m_document->model()->library();
    const Units units = h.info.units;
    const calc::BundleDiameter bundle = calc::bundleDiameter(h, library, usage);
    m_bundle->setText(tr("\u00d8 %1").arg(formatLength(bundle.diameterMm, units)));
    m_bundleNote->setVisible(!bundle.estimatedWireIds.empty());
    m_bundleNote->setText(tr("~ %n wire(s) have no outer diameter in the parts library for their type and "
                             "gauge; their size is estimated from the gauge.",
                             nullptr, int(bundle.estimatedWireIds.size())));

    // Sleeving (plan 8.3). Family: the assigned sleeving's, else the user's pick, else the first.
    const Sleeving *assigned = library.sleeving(s->sleevingId);
    const QStringList families = library.sleevingFamilies();
    QString family;
    if (m_familyChoice && (m_familyChoice->isEmpty() || families.contains(*m_familyChoice)))
        family = *m_familyChoice;
    else if (assigned)
        family = assigned->family;
    else if (!families.isEmpty())
        family = families.first();
    const QSignalBlocker b3(m_family), b4(m_size);
    m_family->clear();
    m_family->addItem(tr("None"), QString());
    for (const QString &f : families)
        m_family->addItem(f, f);
    m_family->setCurrentIndex(std::max(0, m_family->findData(family)));

    m_size->clear();
    std::vector<const Sleeving *> sizes;
    for (const Sleeving &entry : library.sleevings) {
        if (entry.family == family)
            sizes.push_back(&entry);
    }
    std::sort(sizes.begin(), sizes.end(),
              [](const Sleeving *a, const Sleeving *b) { return a->innerDiameterMm < b->innerDiameterMm; });
    m_size->addItem(family.isEmpty() ? QString() : tr("Choose a size"), QString());
    for (const Sleeving *entry : sizes) {
        QString text = tr("%1 (%2 inside)").arg(entry->sizeLabel, formatLength(entry->innerDiameterMm, units));
        if (entry->approximate)
            text += tr(" - approx.");
        m_size->addItem(text, entry->id);
    }
    m_size->setCurrentIndex(std::max(0, m_size->findData(s->sleevingId)));
    m_size->setEnabled(!family.isEmpty());

    const double margin = h.settings.sleevingDiameterMarginPercent;
    m_fit->setVisible(assigned != nullptr);
    if (assigned) {
        switch (calc::checkSleeving(*assigned, bundle.diameterMm, margin)) {
        case calc::SleevingFit::Fits:
            m_fit->setText(tr("Assigned %1 %2 fits.").arg(assigned->family, assigned->sizeLabel));
            break;
        case calc::SleevingFit::TooSmall:
            m_fit->setText(tr("Assigned %1 %2 is too small for this bundle.").arg(assigned->family, assigned->sizeLabel));
            break;
        case calc::SleevingFit::ShrinkTooLoose:
            m_fit->setText(tr("Assigned %1 %2 fits over the bundle but will not shrink tight on it.")
                               .arg(assigned->family, assigned->sizeLabel));
            break;
        }
    }

    m_recommendedId.clear();
    if (family.isEmpty() || usage.empty()) {
        m_recommendation->setText(usage.empty() ? tr("No wires pass through this segment yet.")
                                                : tr("Pick a sleeving type to get a size recommendation."));
    } else {
        const calc::SleevingRecommendation rec = calc::recommendSleeving(library, family, bundle.diameterMm, margin);
        const QString needed = formatLength(rec.requiredInnerDiameterMm, units);
        if (!rec.sleeving) {
            m_recommendation->setText(tr("Nothing in %1 is big enough (needs %2 inside).").arg(family, needed));
        } else {
            m_recommendedId = rec.sleeving->id;
            QString text = tr("Recommended: %1 (needs %2 inside, %3 % margin).")
                               .arg(rec.sleeving->sizeLabel, needed)
                               .arg(QLocale().toString(margin));
            if (rec.fit == calc::SleevingFit::ShrinkTooLoose)
                text += QLatin1Char(' ') + tr("It will not shrink tight on this bundle.");
            if (rec.sleeving->approximate)
                text += QLatin1Char(' ') + tr("Catalog size is approximate.");
            m_recommendation->setText(text);
        }
    }
    m_useRecommended->setEnabled(!m_recommendedId.isEmpty() && m_recommendedId != s->sleevingId);
}

void SegmentPanel::commit()
{
    HarnessModel *model = m_document->model();
    const LayoutSegment *current = model->find<LayoutSegment>(m_id);
    if (!current)
        return;
    const Units units = model->harness().info.units;
    LayoutSegment updated = *current;
    updated.label = m_label->text();
    const QString text = m_length->text();
    const double counted = calc::segmentLengthMm(model->harness(), *current);
    const QString shown = counted > 0 ? formatLength(counted, units, false) : QString();
    if (text != shown) {
        const auto mm = text.trimmed().isEmpty() ? std::optional(0.0) : parseLength(text, units);
        if (!mm) {
            refresh();
            return;
        }
        updated.lengthMm = *mm;
        // A length typed over a route's is a measurement: it stands.
        if (calc::segmentLengthSource(model->harness(), *current) == calc::LengthSource::Route)
            updated.lengthLocked = *mm > 0;
    }
    if (updated != *current)
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(model, updated, tr("Edit segment")));
}

// ---- LayoutNodePanel ------------------------------------------------------------------

LayoutNodePanel::LayoutNodePanel(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_ref(new QComboBox(this))
    , m_segments(new QLabel(this))
    , m_confirm(new QPushButton(tr("&Confirm placement"), this))
{
    m_ref->setToolTip(tr("What this point in the layout is: a connector, a splice, a wire end, or a "
                         "plain branch point."));
    m_confirm->setToolTip(tr("The app joined this point to the loom when its item got wires. Keep it where it "
                             "is (or drag it where it belongs, which confirms it too)."));
    auto *form = new QFormLayout(this);
    form->addRow(tr("Represents:"), m_ref);
    form->addRow(tr("Segments:"), m_segments);
    form->addRow(m_confirm);
    connect(m_ref, &QComboBox::activated, this, &LayoutNodePanel::commit);
    connect(m_confirm, &QPushButton::clicked, this, [this] {
        if (auto command = confirmLayoutPoints(m_document->model(), {m_id}))
            m_document->undoStack()->push(command.release());
    });
    HarnessModel *model = document->model();
    for (auto signal : {&HarnessModel::entityAdded, &HarnessModel::entityChanged, &HarnessModel::entityRemoved})
        connect(model, signal, this, [this] {
            if (isVisible())
                refresh();
        });
}

void LayoutNodePanel::setNode(const QString &id)
{
    m_id = id;
    refresh();
}

void LayoutNodePanel::refresh()
{
    const Harness &h = m_document->model()->harness();
    const LayoutNode *node = m_document->model()->find<LayoutNode>(m_id);
    if (!node)
        return;
    m_confirm->setVisible(node->autoPlaced || node->vehicleEstimated);
    QSet<QString> taken;
    for (const LayoutNode &n : h.layoutNodes) {
        if (n.id != m_id)
            taken.insert(n.refId);
        for (const QString &id : n.sharedRefIds)
            taken.insert(id);
    }
    const QSignalBlocker blocker(m_ref);
    m_ref->clear();
    m_ref->addItem(tr("Branch point (nothing)"), QString());
    for (const LayoutRef &ref : layoutRefs(h)) {
        if (!taken.contains(ref.refId))
            m_ref->addItem(ref.label, ref.refId);
    }
    m_ref->setCurrentIndex(std::max(0, m_ref->findData(node->refId)));
    int segments = 0;
    for (const LayoutSegment &s : h.layoutSegments)
        segments += (s.nodeA == m_id || s.nodeB == m_id) ? 1 : 0;
    m_segments->setText(QString::number(segments));
}

void LayoutNodePanel::commit()
{
    HarnessModel *model = m_document->model();
    const LayoutNode *current = model->find<LayoutNode>(m_id);
    if (!current)
        return;
    LayoutNode updated = *current;
    updated.refId = m_ref->currentData().toString();
    updated.type = LayoutNodeType::Branch;
    for (const LayoutRef &ref : layoutRefs(model->harness())) {
        if (ref.refId == updated.refId)
            updated.type = ref.nodeType;
    }
    if (updated.type == LayoutNodeType::Branch || updated.type == LayoutNodeType::Connector)
        updated.sharedRefIds.clear(); // only splice and free end points share their point
    if (updated != *current)
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutNode>(model, updated, tr("Edit layout node")));
}

// ---- AccessoryPanel ------------------------------------------------------------------

AccessoryPanel::AccessoryPanel(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_kind(new QComboBox(this))
    , m_text(new QLineEdit(this))
    , m_partNumber(new QLineEdit(this))
    , m_cover(new QComboBox(this))
    , m_coverLength(new QLineEdit(this))
    , m_coverUnits(new QLabel(this))
    , m_distance(new QLineEdit(this))
    , m_distanceUnits(new QLabel(this))
    , m_distanceNote(new QLabel(this))
    , m_notes(new CommitTextEdit(this))
    , m_labelFields(new QWidget(this))
{
    m_kind->addItem(tr("Label"), int(AccessoryKind::Label));
    m_kind->addItem(tr("Zip tie / strain relief"), int(AccessoryKind::Tie));
    m_kind->addItem(tr("Mount (clip, clamp, tie mount)"), int(AccessoryKind::Mount));
    m_kind->addItem(tr("Route pin (vehicle view)"), int(AccessoryKind::Pin));
    m_kind->setAccessibleName(tr("Accessory kind"));
    m_text->setAccessibleName(tr("Label text"));
    m_text->setPlaceholderText(tr("what is printed, e.g. ECU or a logo"));
    m_partNumber->setAccessibleName(tr("Accessory part number"));
    m_partNumber->setPlaceholderText(tr("label stock or tie part number"));
    m_cover->setAccessibleName(tr("Label cover"));
    m_cover->setToolTip(tr("Protective cover over the label, e.g. clear heat shrink, from the sleeving "
                           "library. Its length is added to the sleeving totals in the BOM."));
    m_coverLength->setAccessibleName(tr("Cover length"));
    m_distance->setAccessibleName(tr("Distance along the segment"));
    m_distanceNote->setWordWrap(true);
    m_distanceNote->setEnabled(false);

    auto *coverLengthRow = new QHBoxLayout;
    coverLengthRow->addWidget(m_coverLength, 1);
    coverLengthRow->addWidget(m_coverUnits);
    auto *labelForm = new QFormLayout(m_labelFields);
    labelForm->setContentsMargins(0, 0, 0, 0);
    labelForm->addRow(tr("&Text:"), m_text);
    labelForm->addRow(tr("&Cover:"), m_cover);
    labelForm->addRow(tr("Cover length:"), coverLengthRow);

    auto *distanceRow = new QHBoxLayout;
    distanceRow->addWidget(m_distance, 1);
    distanceRow->addWidget(m_distanceUnits);
    auto *form = new QFormLayout;
    form->addRow(tr("&Kind:"), m_kind);
    form->addRow(tr("&Part number:"), m_partNumber);
    form->addRow(m_labelFields);
    auto *distanceLabel = new QLabel(tr("&Distance:"), this);
    distanceLabel->setBuddy(m_distance);
    form->addRow(distanceLabel, distanceRow);
    form->addRow(m_distanceNote);
    form->addRow(tr("&Notes:"), m_notes);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addStretch();

    for (QLineEdit *edit : {m_text, m_partNumber, m_coverLength, m_distance})
        connect(edit, &QLineEdit::editingFinished, this, &AccessoryPanel::commit);
    connect(m_kind, &QComboBox::activated, this, &AccessoryPanel::commit);
    connect(m_cover, &QComboBox::activated, this, &AccessoryPanel::commit);
    m_notes->onCommit = [this] { commit(); };
    HarnessModel *model = document->model();
    connect(model, &HarnessModel::entityChanged, this, [this](EntityKind kind, const QString &) {
        if (kind == EntityKind::LayoutAccessory || kind == EntityKind::LayoutSegment || kind == EntityKind::LayoutNode)
            refresh();
    });
    connect(model, &HarnessModel::libraryChanged, this, &AccessoryPanel::refresh);
    connect(model, &HarnessModel::infoChanged, this, &AccessoryPanel::refresh);
}

void AccessoryPanel::setAccessory(const QString &id)
{
    m_id = id;
    refresh();
}

void AccessoryPanel::refresh()
{
    HarnessModel *model = m_document->model();
    const LayoutAccessory *a = model->find<LayoutAccessory>(m_id);
    if (!a)
        return;
    const Harness &h = model->harness();
    const Units units = h.info.units;
    const QSignalBlocker b1(m_kind), b2(m_text), b3(m_partNumber), b4(m_cover), b5(m_coverLength), b6(m_distance);
    m_kind->setCurrentIndex(m_kind->findData(int(a->kind)));
    m_labelFields->setVisible(a->kind == AccessoryKind::Label);
    m_text->setText(a->text);
    m_partNumber->setText(a->partNumber);
    // Heat shrink first: the usual label cover.
    m_cover->clear();
    m_cover->addItem(tr("None"), QString());
    const Library &library = model->library();
    for (const bool shrink : {true, false}) {
        for (const Sleeving &s : library.sleevings) {
            if ((s.kind == SleevingKind::HeatShrink) == shrink)
                m_cover->addItem(QStringLiteral("%1 %2").arg(s.family, s.sizeLabel), s.id);
        }
    }
    if (!a->coverSleevingId.isEmpty() && m_cover->findData(a->coverSleevingId) < 0)
        m_cover->addItem(tr("%1 (not in library)").arg(a->coverSleevingId), a->coverSleevingId);
    m_cover->setCurrentIndex(m_cover->findData(a->coverSleevingId));
    m_coverLength->setText(a->coverLengthMm > 0 ? formatLength(a->coverLengthMm, units, false) : QString());
    m_coverLength->setEnabled(!a->coverSleevingId.isEmpty());
    m_coverUnits->setText(unitsSymbol(units));
    m_distanceUnits->setText(unitsSymbol(units));
    m_distance->setText(formatLength(a->offsetMm, units, false));
    const LayoutSegment *segment = model->find<LayoutSegment>(a->segmentId);
    const LayoutNode *from = segment ? model->find<LayoutNode>(segment->nodeA) : nullptr;
    QString fromName = from ? layoutRefLabel(h, from->refId) : QString();
    if (fromName.isEmpty())
        fromName = tr("the branch point");
    m_distanceNote->setText(segment && segment->lengthMm > 0
                                ? tr("From %1, along a segment %2 long.").arg(fromName, formatLength(segment->lengthMm, units))
                                : tr("From %1. Give the segment a length to place it by distance.").arg(fromName));
    m_distance->setEnabled(segment && segment->lengthMm > 0);
    m_notes->setTextIfDifferent(a->notes);
}

void AccessoryPanel::commit()
{
    HarnessModel *model = m_document->model();
    const LayoutAccessory *current = model->find<LayoutAccessory>(m_id);
    if (!current)
        return;
    const Units units = model->harness().info.units;
    LayoutAccessory updated = *current;
    updated.kind = AccessoryKind(m_kind->currentData().toInt());
    updated.text = m_text->text().trimmed();
    updated.partNumber = m_partNumber->text().trimmed();
    updated.coverSleevingId = updated.kind == AccessoryKind::Label ? m_cover->currentData().toString() : QString();
    if (updated.coverSleevingId.isEmpty()) {
        updated.coverLengthMm = 0;
    } else if (m_coverLength->text().trimmed().isEmpty()) {
        updated.coverLengthMm = 0;
    } else if (const auto length = parseLength(m_coverLength->text(), units); length && *length >= 0) {
        updated.coverLengthMm = *length;
    }
    const LayoutSegment *segment = model->find<LayoutSegment>(updated.segmentId);
    if (const auto distance = parseLength(m_distance->text(), units);
        distance && segment && segment->lengthMm > 0)
        updated.offsetMm = std::clamp(*distance, 0.0, segment->lengthMm);
    updated.notes = m_notes->toPlainText();
    if (updated != *current)
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutAccessory>(
            model, updated, updated.kind == AccessoryKind::Label ? tr("Edit label") : tr("Edit tie")));
    else
        refresh(); // undo invalid input
}

} // namespace tbh::app
