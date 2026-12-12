// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/properties/WirePanel.h"

#include "Document.h"
#include "commands/EditOps.h"
#include "commands/EntityCommands.h"
#include "model/Queries.h"
#include "calc/Bundle.h"
#include "ui/Format.h"
#include "ui/properties/PanelWidgets.h"

#include <QCoreApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleValidator>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace tbh::app {

WirePanel::WirePanel(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_title(new QLabel(this))
    , m_name(new QLineEdit(this))
    , m_circuitId(new QLineEdit(this))
    , m_base(new WireColorCombo(false, this))
    , m_stripe(new WireColorCombo(true, this))
    , m_baseCustom(new QPushButton(tr("..."), this))
    , m_stripeCustom(new QPushButton(tr("..."), this))
    , m_gauge(new GaugeEditor(this))
    , m_wireType(new QComboBox(this))
    , m_outerDiameter(new QLabel(this))
    , m_length(new QLabel(this))
    , m_lengthDetail(new QLabel(this))
    , m_lengthOverride(new QLineEdit(this))
    , m_overrideUnits(new QLabel(this))
    , m_factory(new QCheckBox(tr("&Factory wire (already there, not built)"), this))
{
    m_title->setWordWrap(true);
    QFont titleFont = m_title->font();
    titleFont.setBold(true);
    m_title->setFont(titleFont);
    for (QPushButton *button : {m_baseCustom, m_stripeCustom})
        button->setFixedWidth(32);
    m_baseCustom->setToolTip(tr("Pick a custom wire color"));
    m_baseCustom->setAccessibleName(tr("Pick a custom wire color"));
    m_stripeCustom->setToolTip(tr("Pick a custom stripe color"));
    m_stripeCustom->setAccessibleName(tr("Pick a custom stripe color"));
    m_base->setAccessibleName(tr("Wire color"));
    m_stripe->setAccessibleName(tr("Stripe color"));
    m_gauge->setAccessibleName(tr("Gauge"));
    m_lengthOverride->setAccessibleName(tr("Length override"));
    m_length->setAccessibleName(tr("Cut length"));
    m_lengthDetail->setAccessibleName(tr("How the cut length was calculated"));
    m_wireType->setToolTip(tr("Wire types and their outer diameters come from the parts library "
                              "(Edit > Parts Library)."));
    m_outerDiameter->setWordWrap(true);
    QFont lengthFont = m_length->font();
    lengthFont.setBold(true);
    m_length->setFont(lengthFont);
    m_length->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_lengthDetail->setWordWrap(true);
    m_lengthDetail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont detailFont = m_lengthDetail->font();
    detailFont.setPointSizeF(detailFont.pointSizeF() * 0.9);
    m_lengthDetail->setFont(detailFont);
    auto *validator = new QDoubleValidator(0, 1e7, 3, this);
    validator->setNotation(QDoubleValidator::StandardNotation);
    m_lengthOverride->setValidator(validator);
    m_lengthOverride->setPlaceholderText(tr("none"));

    auto row = [this](QWidget *a, QWidget *b) {
        auto *layout = new QHBoxLayout;
        layout->addWidget(a, 1);
        layout->addWidget(b);
        return layout;
    };
    auto *form = new QFormLayout;
    form->addRow(m_title);
    form->addRow(tr("Circuit &ID:"), m_circuitId);
    form->addRow(tr("&Name:"), m_name);
    form->addRow(tr("Color:"), row(m_base, m_baseCustom));
    form->addRow(tr("Stripe:"), row(m_stripe, m_stripeCustom));
    form->addRow(tr("Gauge:"), m_gauge);
    form->addRow(tr("Wire &type:"), m_wireType);
    form->addRow(tr("Outer diameter:"), m_outerDiameter);
    form->addRow(tr("Cut length:"), m_length);
    form->addRow(m_lengthDetail);
    form->addRow(tr("Length override:"), row(m_lengthOverride, m_overrideUnits));
    m_current = new QLineEdit(this);
    m_current->setAccessibleName(tr("Design current in amps"));
    m_current->setValidator(new QDoubleValidator(0, 10000, 2, m_current));
    m_current->setToolTip(tr("What the circuit draws, or its fuse rating, in amps. Bulkhead contacts are "
                             "sized from it. Empty = not known."));
    m_currentSource = new QLineEdit(this);
    m_currentSource->setAccessibleName(tr("Where the current comes from"));
    m_currentSource->setPlaceholderText(tr("e.g. fuse F3, or the datasheet"));
    auto *currentLabel = new QLabel(tr("C&urrent:"), this); // a row holding a layout gets no buddy
    currentLabel->setBuddy(m_current);
    form->addRow(currentLabel, row(m_current, new QLabel(tr("A"), this)));
    form->addRow(tr("Current source:"), m_currentSource);
    m_factory->setToolTip(tr("Part of the existing (factory) harness: drawn dashed, and left out of "
                             "the BOM, cut list and pinouts. Right-click a wire to cut it for an add-on."));
    form->addRow(m_factory);

    m_endA = makeEndEditor(tr("End A"));
    m_endB = makeEndEditor(tr("End B"));

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_endA.box);
    layout->addWidget(m_endB.box);
    layout->addStretch();

    m_circuitId->setToolTip(tr("Unique circuit number for build prints. New wires are numbered "
                               "automatically; the Problems panel flags an ID used twice."));
    connect(m_circuitId, &QLineEdit::editingFinished, this, [this] {
        const QString id = m_circuitId->text().trimmed();
        apply([&](Wire &w) { w.circuitId = id; }, tr("Change circuit ID"));
    });
    connect(m_name, &QLineEdit::editingFinished, this, [this] {
        const QString name = m_name->text();
        apply([&](Wire &w) { w.name = name; }, tr("Rename wire"));
    });
    auto commitColor = [this](WireColorCombo *combo, bool stripe) {
        const auto value = combo->value();
        if (!value) {
            refresh(); // invalid or "(multiple)" left empty: restore
            return;
        }
        apply([&](Wire &w) { (stripe ? w.stripeColor : w.baseColor) = *value; },
              stripe ? tr("Set stripe color") : tr("Set wire color"));
        rememberStyle();
    };
    for (auto [combo, stripe] : {std::pair{m_base, false}, std::pair{m_stripe, true}}) {
        connect(combo, &QComboBox::activated, this, [=] { commitColor(combo, stripe); });
        connect(combo->lineEdit(), &QLineEdit::editingFinished, this, [=] { commitColor(combo, stripe); });
    }
    for (auto [button, combo, stripe] :
         {std::tuple{m_baseCustom, m_base, false}, std::tuple{m_stripeCustom, m_stripe, true}}) {
        connect(button, &QPushButton::clicked, this, [=, this] {
            const QColor color = QColorDialog::getColor(Qt::white, this, tr("Wire Color"));
            if (!color.isValid())
                return;
            combo->setValue(color.name());
            commitColor(combo, stripe);
        });
    }
    m_gauge->onCommit = [this] {
        const auto gauge = m_gauge->value();
        if (!gauge) {
            refresh();
            return;
        }
        apply([&](Wire &w) { w.gauge = *gauge; }, tr("Set gauge"));
        rememberStyle();
    };
    connect(m_wireType, &QComboBox::activated, this, [this] {
        const QVariant data = m_wireType->currentData();
        if (!data.isValid())
            return; // "(multiple)" placeholder
        const QString type = data.toString();
        apply([&](Wire &w) { w.wireTypeId = type; }, tr("Set wire type"));
        rememberStyle();
    });
    connect(m_lengthOverride, &QLineEdit::editingFinished, this, [this] {
        const QString text = m_lengthOverride->text().trimmed();
        std::optional<double> mm;
        if (!text.isEmpty())
            mm = unitsToMm(QLocale().toDouble(text), m_document->model()->harness().info.units);
        apply([&](Wire &w) { w.lengthOverrideMm = mm; }, tr("Set length override"));
    });

    connect(m_current, &QLineEdit::editingFinished, this, [this] {
        const QString text = m_current->text().trimmed();
        if (text.isEmpty() && m_current->placeholderText() == tr("(multiple)"))
            return; // left the mixed values alone
        std::optional<double> amps;
        if (!text.isEmpty())
            amps = QLocale().toDouble(text);
        apply([&](Wire &w) { w.currentA = amps; }, tr("Set current"));
    });
    connect(m_currentSource, &QLineEdit::editingFinished, this, [this] {
        const QString text = m_currentSource->text().trimmed();
        if (text.isEmpty() && m_currentSource->placeholderText() == tr("(multiple)"))
            return;
        apply([&](Wire &w) { w.currentSource = text; }, tr("Set current source"));
    });

    connect(m_factory, &QCheckBox::clicked, this, [this](bool on) {
        apply([&](Wire &w) { w.factory = on; }, on ? tr("Mark as factory wire") : tr("Mark as add-on wire"));
    });

    HarnessModel *model = document->model();
    connect(model, &HarnessModel::entityChanged, this, [this](EntityKind kind, const QString &id) {
        if ((kind == EntityKind::Wire && m_ids.contains(id)) || kind == EntityKind::FreeEnd)
            refresh();
    });
    connect(model, &HarnessModel::infoChanged, this, &WirePanel::refresh);
    // Lengths depend on the layout and settings.
    connect(model, &HarnessModel::settingsChanged, this, &WirePanel::refresh);
    connect(model, &HarnessModel::libraryChanged, this, &WirePanel::refresh);
    for (auto signal : {&HarnessModel::entityAdded, &HarnessModel::entityChanged, &HarnessModel::entityRemoved})
        connect(model, signal, this, [this](EntityKind kind) {
            if (isVisible() && (kind == EntityKind::LayoutNode || kind == EntityKind::LayoutSegment))
                refresh();
        });
}

void WirePanel::refreshLength(const std::vector<Wire> &wires)
{
    const Harness &h = m_document->model()->harness();
    const calc::LayoutGraph graph(h);
    if (wires.size() == 1) {
        const WireLengthText text = describeWireLength(h, wires.front(), calc::wireLength(h, graph, wires.front()));
        m_length->setText(text.headline);
        m_lengthDetail->setText(text.detail);
        return;
    }
    double total = 0;
    int unknown = 0;
    for (const Wire &w : wires) {
        const calc::WireLength l = calc::wireLength(h, graph, w);
        if (l.isKnown())
            total += l.cutMm;
        else
            ++unknown;
    }
    m_length->setText(tr("%1 total").arg(formatLength(total, h.info.units)));
    m_lengthDetail->setText(unknown ? tr("%n selected wire(s) not routed and not counted.", nullptr, unknown)
                                    : QString());
}

WirePanel::EndEditor WirePanel::makeEndEditor(const QString &title)
{
    EndEditor e;
    e.box = new QGroupBox(title, this);
    e.description = new QLabel(e.box);
    e.description->setWordWrap(true);
    e.freeEnd = new FreeEndEditor(m_document, e.box);
    auto *layout = new QVBoxLayout(e.box);
    layout->addWidget(e.description);
    layout->addWidget(e.freeEnd);
    return e;
}

std::vector<Wire> WirePanel::selectedWires() const
{
    std::vector<Wire> wires;
    for (const Wire &w : m_document->model()->harness().wires) {
        if (m_ids.contains(w.id))
            wires.push_back(w);
    }
    return wires;
}

void WirePanel::setWires(const QSet<QString> &ids)
{
    m_ids = ids;
    refresh();
}

void WirePanel::refresh()
{
    const std::vector<Wire> wires = selectedWires();
    if (wires.empty())
        return;
    const Harness &h = m_document->model()->harness();
    const Wire &first = wires.front();
    const bool single = wires.size() == 1;
    auto same = [&](auto getter) {
        return std::all_of(wires.begin(), wires.end(), [&](const Wire &w) { return getter(w) == getter(first); });
    };

    const QSignalBlocker b0(m_circuitId);
    m_circuitId->setEnabled(single);
    m_circuitId->setText(single ? first.circuitId : QString());
    const QSignalBlocker b1(m_name), b2(m_base), b3(m_stripe), b4(m_wireType), b5(m_lengthOverride);
    m_title->setText(single ? describeWire(h, first) : tr("%n wires selected", nullptr, int(wires.size())));
    m_name->setEnabled(single);
    m_name->setText(single ? first.name : QString());

    if (same([](const Wire &w) { return w.baseColor; }))
        m_base->setValue(first.baseColor);
    else
        m_base->setMixed();
    if (same([](const Wire &w) { return w.stripeColor; }))
        m_stripe->setValue(first.stripeColor);
    else
        m_stripe->setMixed();
    if (same([](const Wire &w) { return w.gauge; }))
        m_gauge->setValue(first.gauge);
    else
        m_gauge->setMixed();
    const Library &library = m_document->model()->library();
    const bool mixedType = !same([](const Wire &w) { return w.wireTypeId; });
    m_wireType->clear();
    if (mixedType)
        m_wireType->addItem(tr("(multiple)")); // no data: not applicable
    m_wireType->addItem(tr("None"), QString());
    for (const WireType &t : library.wireTypes)
        m_wireType->addItem(t.approximate ? tr("%1 (approx.)").arg(t.name) : t.name, t.id);
    if (!mixedType && !first.wireTypeId.isEmpty() && !library.wireType(first.wireTypeId))
        m_wireType->addItem(tr("%1 (not in library)").arg(first.wireTypeId), first.wireTypeId);
    m_wireType->setCurrentIndex(mixedType ? 0 : std::max(0, m_wireType->findData(first.wireTypeId)));

    if (single) {
        const calc::WireDiameter od = calc::wireOuterDiameter(library, first);
        const WireType *type = library.wireType(first.wireTypeId);
        QString text = formatLength(od.odMm, h.info.units);
        if (od.estimated)
            text += QLatin1Char(' ') + tr("(estimated from the gauge; add this type and gauge to the parts library)");
        else if (type && type->approximate)
            text += QLatin1Char(' ') + tr("(approximate library value)");
        m_outerDiameter->setText(text);
    } else {
        m_outerDiameter->setText(tr("(several wires)"));
    }

    const Units units = h.info.units;
    m_overrideUnits->setText(unitsSymbol(units));
    if (same([](const Wire &w) { return w.lengthOverrideMm; })) {
        m_lengthOverride->setText(first.lengthOverrideMm
                                      ? QLocale().toString(mmToUnits(*first.lengthOverrideMm, units), 'f', 2)
                                      : QString());
        m_lengthOverride->setPlaceholderText(tr("none"));
    } else {
        m_lengthOverride->clear();
        m_lengthOverride->setPlaceholderText(tr("(multiple)"));
    }

    {
        const QSignalBlocker block1(m_current), block2(m_currentSource);
        if (same([](const Wire &w) { return w.currentA; })) {
            m_current->setText(first.currentA ? QLocale().toString(*first.currentA, 'g', 6) : QString());
            m_current->setPlaceholderText(tr("not known"));
        } else {
            m_current->clear();
            m_current->setPlaceholderText(tr("(multiple)"));
        }
        if (same([](const Wire &w) { return w.currentSource; })) {
            m_currentSource->setText(first.currentSource);
            m_currentSource->setPlaceholderText(tr("e.g. fuse F3, or the datasheet"));
        } else {
            m_currentSource->clear();
            m_currentSource->setPlaceholderText(tr("(multiple)"));
        }
    }

    {
        const QSignalBlocker block(m_factory);
        if (same([](const Wire &w) { return w.factory; })) {
            m_factory->setTristate(false);
            m_factory->setChecked(first.factory);
        } else {
            m_factory->setCheckState(Qt::PartiallyChecked);
        }
    }

    refreshLength(wires);

    m_endA.box->setVisible(single);
    m_endB.box->setVisible(single);
    if (single) {
        refreshEnd(m_endA, first, false);
        refreshEnd(m_endB, first, true);
    }
}

void WirePanel::refreshEnd(EndEditor &e, const Wire &wire, bool endB)
{
    const WireEnd &end = endB ? wire.endB : wire.endA;
    const auto *free = std::get_if<FreeEndRef>(&end);
    e.description->setText(describeWireEnd(m_document->model()->harness(), end));
    e.freeEnd->setVisible(free != nullptr);
    if (free)
        e.freeEnd->setFreeEnd(free->freeEndId);
}

void WirePanel::apply(const std::function<void(Wire &)> &change, const QString &undoText)
{
    std::vector<Wire> wires = selectedWires();
    for (Wire &w : wires)
        change(w);
    auto command = updateWires(m_document->model(), wires, undoText);
    if (command->childCount() > 0)
        m_document->undoStack()->push(command.release());
}

void WirePanel::rememberStyle()
{
    const std::vector<Wire> wires = selectedWires();
    if (wires.empty())
        return;
    const Wire &w = wires.front();
    m_document->setWireStyle({w.baseColor, w.stripeColor, w.gauge, w.wireTypeId});
}

// ---- FreeEndEditor -----------------------------------------------------------------

namespace {

class SymbolTr
{
    Q_DECLARE_TR_FUNCTIONS(SchematicSymbol)
};

// The schematic symbol choices of a splice or free end.
QComboBox *symbolCombo(QWidget *parent)
{
    auto *combo = new QComboBox(parent);
    combo->addItem(SymbolTr::tr("None"), int(SchematicSymbol::None));
    combo->addItem(SymbolTr::tr("Ground"), int(SchematicSymbol::Ground));
    combo->addItem(SymbolTr::tr("Chassis ground"), int(SchematicSymbol::ChassisGround));
    combo->addItem(SymbolTr::tr("Power (label names the supply)"), int(SchematicSymbol::Power));
    combo->setToolTip(SymbolTr::tr("Drawn on the schematic so a ground or supply point stands out. "
                                   "The part itself does not change."));
    return combo;
}

} // namespace

FreeEndEditor::FreeEndEditor(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_kind(new QComboBox(this))
    , m_terminal(new QLineEdit(this))
    , m_label(new QLineEdit(this))
    , m_symbol(symbolCombo(this))
{
    m_kind->addItem(tr("Flying lead"), int(FreeEndKind::FlyingLead));
    m_kind->addItem(tr("Eyelet"), int(FreeEndKind::Eyelet));
    m_kind->addItem(tr("Ring terminal"), int(FreeEndKind::RingTerminal));
    m_kind->addItem(tr("Bare end"), int(FreeEndKind::Bare));
    m_kind->addItem(tr("Cut (wire cut here)"), int(FreeEndKind::Cut));
    auto *form = new QFormLayout(this);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(tr("End type:"), m_kind);
    form->addRow(tr("Terminal P/N:"), m_terminal);
    form->addRow(tr("Label:"), m_label);
    form->addRow(tr("Symbol:"), m_symbol);
    m_module = new QComboBox(this);
    m_module->setAccessibleName(tr("Module"));
    form->addRow(tr("Module:"), m_module);
    connect(m_module, &QComboBox::activated, this, &FreeEndEditor::commit);
    connect(document->model(), &HarnessModel::modulesChanged, this, &FreeEndEditor::refresh);
    connect(m_kind, &QComboBox::activated, this, &FreeEndEditor::commit);
    connect(m_symbol, &QComboBox::activated, this, &FreeEndEditor::commit);
    connect(m_terminal, &QLineEdit::editingFinished, this, &FreeEndEditor::commit);
    connect(m_label, &QLineEdit::editingFinished, this, &FreeEndEditor::commit);
    connect(document->model(), &HarnessModel::entityChanged, this, [this](EntityKind kind, const QString &id) {
        if (kind == EntityKind::FreeEnd && id == m_id)
            refresh();
    });
}

void FreeEndEditor::setFreeEnd(const QString &id)
{
    m_id = id;
    refresh();
}

void FreeEndEditor::refresh()
{
    const FreeEnd *f = m_document->model()->find<FreeEnd>(m_id);
    if (!f)
        return;
    const QSignalBlocker b1(m_kind), b2(m_terminal), b3(m_label), b4(m_symbol);
    m_kind->setCurrentIndex(m_kind->findData(int(f->kind)));
    m_terminal->setText(f->terminalPartNumber);
    m_label->setText(f->label);
    m_symbol->setCurrentIndex(m_symbol->findData(int(f->symbol)));
    fillModuleCombo(m_module, m_document->model()->harness(), f->moduleId);
}

void FreeEndEditor::commit()
{
    const FreeEnd *current = m_document->model()->find<FreeEnd>(m_id);
    if (!current)
        return;
    FreeEnd updated = *current;
    updated.kind = FreeEndKind(m_kind->currentData().toInt());
    updated.terminalPartNumber = m_terminal->text();
    updated.label = m_label->text();
    updated.symbol = SchematicSymbol(m_symbol->currentData().toInt());
    updated.moduleId = m_module->currentData().toString();
    if (auto command = updateFreeEnd(m_document->model(), updated, tr("Edit free end")))
        m_document->undoStack()->push(command.release());
}

// ---- SplicePanel -------------------------------------------------------------------

SplicePanel::SplicePanel(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_label(new QLineEdit(this))
    , m_partNumber(new QLineEdit(this))
    , m_symbol(symbolCombo(this))
{
    auto *form = new QFormLayout(this);
    form->addRow(tr("&Label:"), m_label);
    form->addRow(tr("&Part number:"), m_partNumber);
    form->addRow(tr("S&ymbol:"), m_symbol);
    m_module = new QComboBox(this);
    form->addRow(tr("Mod&ule:"), m_module);
    connect(m_module, &QComboBox::activated, this, &SplicePanel::commit);
    connect(document->model(), &HarnessModel::modulesChanged, this, &SplicePanel::refresh);
    connect(m_symbol, &QComboBox::activated, this, &SplicePanel::commit);
    connect(m_label, &QLineEdit::editingFinished, this, &SplicePanel::commit);
    connect(m_partNumber, &QLineEdit::editingFinished, this, &SplicePanel::commit);
    connect(document->model(), &HarnessModel::entityChanged, this, [this](EntityKind kind, const QString &id) {
        if (kind == EntityKind::Splice && id == m_id)
            refresh();
    });
}

void SplicePanel::setSplice(const QString &id)
{
    m_id = id;
    refresh();
}

void SplicePanel::refresh()
{
    const Splice *s = m_document->model()->find<Splice>(m_id);
    if (!s)
        return;
    const QSignalBlocker b1(m_label), b2(m_partNumber), b3(m_symbol);
    m_label->setText(s->label);
    m_partNumber->setText(s->partNumber);
    m_symbol->setCurrentIndex(m_symbol->findData(int(s->symbol)));
    fillModuleCombo(m_module, m_document->model()->harness(), s->moduleId);
}

void SplicePanel::commit()
{
    const Splice *current = m_document->model()->find<Splice>(m_id);
    if (!current)
        return;
    Splice updated = *current;
    updated.label = m_label->text();
    updated.partNumber = m_partNumber->text();
    updated.symbol = SchematicSymbol(m_symbol->currentData().toInt());
    updated.moduleId = m_module->currentData().toString();
    if (updated != *current)
        m_document->undoStack()->push(
            new UpdateEntityCommand<Splice>(m_document->model(), updated, tr("Edit splice")));
}

} // namespace tbh::app
