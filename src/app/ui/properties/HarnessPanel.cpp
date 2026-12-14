// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/properties/HarnessPanel.h"

#include "Document.h"
#include "commands/EditOps.h"
#include "commands/HarnessCommands.h"
#include "ui/Format.h"
#include "ui/UnitsCombo.h"
#include "ui/properties/PanelWidgets.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QPushButton>
#include <QTableWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace tbh::app {

HarnessPanel::HarnessPanel(Document *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_name(new QLineEdit(this))
    , m_partNumber(new QLineEdit(this))
    , m_revision(new QLineEdit(this))
    , m_author(new QLineEdit(this))
    , m_units(new QComboBox(this))
    , m_description(new CommitTextEdit(this))
    , m_serviceLoop(new QDoubleSpinBox(this))
    , m_twistTakeUp(new QDoubleSpinBox(this))
    , m_rounding(new QLineEdit(this))
    , m_maxUntwisted(new QLineEdit(this))
    , m_maxSupportSpacing(new QLineEdit(this))
    , m_wasteWire(new QDoubleSpinBox(this))
    , m_wasteSleeving(new QDoubleSpinBox(this))
    , m_packing(new QDoubleSpinBox(this))
    , m_sleevingMargin(new QDoubleSpinBox(this))
{
    fillUnitsCombo(m_units);
    auto *info = new QFormLayout;
    info->addRow(tr("&Name:"), m_name);
    info->addRow(tr("&Part number:"), m_partNumber);
    info->addRow(tr("&Revision:"), m_revision);
    info->addRow(tr("&Author:"), m_author);
    info->addRow(tr("&Units:"), m_units);
    info->addRow(tr("&Description:"), m_description);

    for (QDoubleSpinBox *percent : {m_serviceLoop, m_twistTakeUp, m_wasteWire, m_wasteSleeving, m_sleevingMargin}) {
        percent->setRange(0, 100);
        percent->setDecimals(1);
        percent->setSuffix(QStringLiteral(" %"));
        percent->setKeyboardTracking(false);
    }
    m_packing->setRange(0.1, 1.0);
    m_packing->setDecimals(2);
    m_packing->setSingleStep(0.05);
    m_packing->setKeyboardTracking(false);

    auto lengthRow = [this](QLineEdit *edit) {
        auto *unit = new QLabel(this);
        m_unitLabels.push_back(unit);
        auto *row = new QHBoxLayout;
        row->addWidget(edit, 1);
        row->addWidget(unit);
        return row;
    };

    auto *lengths = new QGroupBox(tr("Wire length"), this);
    auto *lengthsForm = new QFormLayout(lengths);
    lengthsForm->addRow(tr("Service loop:"), m_serviceLoop);
    lengthsForm->addRow(tr("Twist take-up:"), m_twistTakeUp);
    m_twistTakeUp->setToolTip(tr("Extra length for the wires of a twisted cable you build, as a percentage of "
                                 "their run. The default is approximate: it depends on the twist rate and wire "
                                 "size, so check it against a test piece."));
    lengthsForm->addRow(tr("Round cut length up to:"), lengthRow(m_rounding));
    m_rounding->setAccessibleName(tr("Round cut length up to"));
    m_rounding->setToolTip(tr("Cut lengths are rounded up to a multiple of this. 0 = no rounding."));
    lengthsForm->addRow(tr("Max untwisted at a breakout:"), lengthRow(m_maxUntwisted));
    m_maxUntwisted->setAccessibleName(tr("Max untwisted at a breakout"));
    m_maxUntwisted->setPlaceholderText(tr("not set"));
    m_maxUntwisted->setToolTip(tr("How far the wires of a twisted or shielded cable may run untwisted past the "
                                  "breakout at each end. Take it from your build standard or the device "
                                  "maker. Empty = not checked; the Problems panel says so."));
    lengthsForm->addRow(tr("Max spacing between supports:"), lengthRow(m_maxSupportSpacing));
    m_maxSupportSpacing->setAccessibleName(tr("Max spacing between supports"));
    m_maxSupportSpacing->setPlaceholderText(tr("not set"));
    m_maxSupportSpacing->setToolTip(tr("Longest run a loom may take in the vehicle between supports (mounts, and "
                                       "the connectors at its ends). The Vehicle view suggests mounts no further "
                                       "apart. Take it from your build standard. Empty = not checked."));

    auto *allowances = new QGroupBox(tr("End allowances (strip, terminal, slack)"), this);
    auto *allowanceForm = new QFormLayout(allowances);
    const std::pair<EndType, QString> endTypes[] = {
        {EndType::Pin, tr("Pin / terminal:")}, {EndType::Splice, tr("Splice:")},
        {EndType::FlyingLead, tr("Flying lead:")}, {EndType::Eyelet, tr("Eyelet:")},
        {EndType::RingTerminal, tr("Ring terminal:")}, {EndType::Bare, tr("Bare end:")}};
    for (const auto &[type, label] : endTypes) {
        auto *edit = new QLineEdit(this);
        edit->setAccessibleName(tr("End allowance, %1").arg(QString(label).remove(QLatin1Char(':'))));
        m_allowances[type] = edit;
        allowanceForm->addRow(label, lengthRow(edit));
        connect(edit, &QLineEdit::editingFinished, this, &HarnessPanel::commitSettings);
    }

    auto *bom = new QGroupBox(tr("BOM and bundles"), this);
    auto *bomForm = new QFormLayout(bom);
    bomForm->addRow(tr("Wire waste factor:"), m_wasteWire);
    bomForm->addRow(tr("Sleeving waste factor:"), m_wasteSleeving);
    bomForm->addRow(tr("Bundle packing factor:"), m_packing);
    bomForm->addRow(tr("Sleeving size margin:"), m_sleevingMargin);

    auto *modules = new QGroupBox(tr("Modules"), this);
    modules->setToolTip(tr("Harnesses built and installed as units, joined at bulkhead connectors. Each "
                           "connector, splice and flying lead names its module in its properties."));
    m_modules = new QTableWidget(0, 2, this);
    m_modules->setHorizontalHeaderLabels({tr("Name"), tr("Part number")});
    m_modules->horizontalHeader()->setStretchLastSection(true);
    m_modules->verticalHeader()->hide();
    m_modules->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_modules->setSelectionMode(QAbstractItemView::SingleSelection);
    m_modules->setAccessibleName(tr("Modules"));
    m_modules->setMinimumHeight(120);
    m_modules->setMaximumHeight(170);
    auto *addModule = new QPushButton(tr("Add module"), this);
    m_removeModule = new QPushButton(tr("Delete module"), this);
    m_removeModule->setToolTip(tr("Its connectors, splices and leads stay, in no module."));
    auto *moduleButtons = new QHBoxLayout;
    moduleButtons->addWidget(addModule);
    moduleButtons->addWidget(m_removeModule);
    moduleButtons->addStretch();
    auto *modulesLayout = new QVBoxLayout(modules);
    modulesLayout->addWidget(m_modules);
    modulesLayout->addLayout(moduleButtons);
    connect(m_modules, &QTableWidget::itemChanged, this, &HarnessPanel::commitModules);
    connect(m_modules, &QTableWidget::itemSelectionChanged, this,
            [this] { m_removeModule->setEnabled(m_modules->currentRow() >= 0); });
    connect(addModule, &QPushButton::clicked, this, [this] {
        HarnessModel *model = m_document->model();
        std::vector<Module> list = model->harness().modules;
        Module m;
        m.id = newId();
        m.name = tr("Module %1").arg(list.size() + 1);
        list.push_back(m);
        m_document->undoStack()->push(new SetModulesCommand(model, std::move(list), tr("Add module")));
        m_modules->setCurrentCell(m_modules->rowCount() - 1, 0);
        m_modules->editItem(m_modules->item(m_modules->rowCount() - 1, 0));
    });
    connect(m_removeModule, &QPushButton::clicked, this, [this] {
        const int row = m_modules->currentRow();
        const auto &list = m_document->model()->harness().modules;
        if (row < 0 || row >= int(list.size()))
            return;
        if (auto command = removeModule(m_document->model(), list[size_t(row)].id))
            m_document->undoStack()->push(command.release());
    });

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(info);
    layout->addWidget(modules);
    layout->addWidget(lengths);
    layout->addWidget(allowances);
    layout->addWidget(bom);
    layout->addStretch();

    for (QLineEdit *edit : {m_name, m_partNumber, m_revision, m_author})
        connect(edit, &QLineEdit::editingFinished, this, &HarnessPanel::commitInfo);
    connect(m_units, &QComboBox::activated, this, &HarnessPanel::commitInfo);
    m_description->onCommit = [this] { commitInfo(); };
    connect(m_rounding, &QLineEdit::editingFinished, this, &HarnessPanel::commitSettings);
    connect(m_maxUntwisted, &QLineEdit::editingFinished, this, &HarnessPanel::commitSettings);
    connect(m_maxSupportSpacing, &QLineEdit::editingFinished, this, &HarnessPanel::commitSettings);
    for (QDoubleSpinBox *spin : {m_serviceLoop, m_twistTakeUp, m_wasteWire, m_wasteSleeving, m_packing, m_sleevingMargin})
        connect(spin, &QDoubleSpinBox::valueChanged, this, &HarnessPanel::commitSettings);

    HarnessModel *model = m_document->model();
    connect(model, &HarnessModel::harnessReset, this, &HarnessPanel::refresh);
    connect(model, &HarnessModel::infoChanged, this, &HarnessPanel::refresh);
    connect(model, &HarnessModel::settingsChanged, this, &HarnessPanel::refresh);
    connect(model, &HarnessModel::harnessReset, this, &HarnessPanel::refreshModules);
    connect(model, &HarnessModel::modulesChanged, this, &HarnessPanel::refreshModules);
    refresh();
    refreshModules();
}

void HarnessPanel::refresh()
{
    const Harness &h = m_document->model()->harness();
    const HarnessInfo &info = h.info;
    const Settings &s = h.settings;
    const QSignalBlocker b1(m_name), b2(m_revision), b3(m_author), b4(m_units), b5(m_serviceLoop),
        b6(m_wasteWire), b7(m_wasteSleeving), b8(m_packing), b9(m_sleevingMargin), b10(m_partNumber), b11(m_twistTakeUp);
    m_name->setText(info.name);
    m_partNumber->setText(info.partNumber);
    m_revision->setText(info.revision);
    m_author->setText(info.author);
    setComboUnits(m_units, info.units);
    m_description->setTextIfDifferent(info.description);

    m_serviceLoop->setValue(s.serviceLoopPercent);
    m_twistTakeUp->setValue(s.twistTakeUpPercent);
    m_rounding->setText(formatLength(s.lengthRoundingIncrementMm, info.units, false));
    m_maxUntwisted->setText(s.maxUntwistedMm ? formatLength(*s.maxUntwistedMm, info.units, false) : QString());
    m_maxSupportSpacing->setText(s.maxSupportSpacingMm ? formatLength(*s.maxSupportSpacingMm, info.units, false)
                                                       : QString());
    m_wasteWire->setValue(s.wasteFactorWirePercent);
    m_wasteSleeving->setValue(s.wasteFactorSleevingPercent);
    m_packing->setValue(s.packingFactor);
    m_sleevingMargin->setValue(s.sleevingDiameterMarginPercent);
    for (const auto &[type, edit] : m_allowances) {
        const auto it = s.stripAllowanceMm.find(type);
        edit->setText(formatLength(it == s.stripAllowanceMm.end() ? 0.0 : it->second, info.units, false));
    }
    for (QLabel *label : m_unitLabels)
        label->setText(unitsSymbol(info.units));
}

void HarnessPanel::commitInfo()
{
    HarnessModel *model = m_document->model();
    HarnessInfo info = model->harness().info;
    info.name = m_name->text();
    info.partNumber = m_partNumber->text();
    info.revision = m_revision->text();
    info.author = m_author->text();
    info.units = comboUnits(m_units);
    info.description = m_description->toPlainText();
    if (info != model->harness().info)
        m_document->undoStack()->push(new SetHarnessInfoCommand(model, std::move(info)));
}

void HarnessPanel::commitSettings()
{
    HarnessModel *model = m_document->model();
    const Units units = model->harness().info.units;
    const Settings &current = model->harness().settings;
    Settings s = current;
    s.serviceLoopPercent = m_serviceLoop->value();
    s.twistTakeUpPercent = m_twistTakeUp->value();
    s.wasteFactorWirePercent = m_wasteWire->value();
    s.wasteFactorSleevingPercent = m_wasteSleeving->value();
    s.packingFactor = m_packing->value();
    s.sleevingDiameterMarginPercent = m_sleevingMargin->value();

    // Keep stored values when the displayed text was not edited (avoids unit round-off).
    auto readLength = [&](QLineEdit *edit, double storedMm) -> std::optional<double> {
        if (edit->text() == formatLength(storedMm, units, false))
            return storedMm;
        return parseLength(edit->text(), units);
    };
    const auto rounding = readLength(m_rounding, current.lengthRoundingIncrementMm);
    if (!rounding) {
        refresh();
        return;
    }
    s.lengthRoundingIncrementMm = *rounding;
    if (m_maxUntwisted->text().trimmed().isEmpty()) {
        s.maxUntwistedMm.reset();
    } else {
        const auto limit = readLength(m_maxUntwisted, current.maxUntwistedMm.value_or(0.0));
        if (!limit) {
            refresh();
            return;
        }
        s.maxUntwistedMm = *limit > 0 ? limit : std::nullopt;
    }
    if (m_maxSupportSpacing->text().trimmed().isEmpty()) {
        s.maxSupportSpacingMm.reset();
    } else {
        const auto limit = readLength(m_maxSupportSpacing, current.maxSupportSpacingMm.value_or(0.0));
        if (!limit) {
            refresh();
            return;
        }
        s.maxSupportSpacingMm = *limit > 0 ? limit : std::nullopt;
    }
    for (const auto &[type, edit] : m_allowances) {
        const auto it = current.stripAllowanceMm.find(type);
        const double stored = it == current.stripAllowanceMm.end() ? 0.0 : it->second;
        const auto value = readLength(edit, stored);
        if (!value) {
            refresh();
            return;
        }
        if (*value == 0.0 && it == current.stripAllowanceMm.end())
            continue; // keep "unset" (0) as unset
        s.stripAllowanceMm[type] = *value;
    }
    if (s != current)
        m_document->undoStack()->push(new SetHarnessSettingsCommand(model, std::move(s)));
}

void HarnessPanel::refreshModules()
{
    const auto &list = m_document->model()->harness().modules;
    const QSignalBlocker block(m_modules);
    const int row = m_modules->currentRow();
    m_modules->setRowCount(int(list.size()));
    for (int i = 0; i < int(list.size()); ++i) {
        m_modules->setItem(i, 0, new QTableWidgetItem(list[size_t(i)].name));
        m_modules->setItem(i, 1, new QTableWidgetItem(list[size_t(i)].partNumber));
    }
    if (row >= 0 && row < m_modules->rowCount())
        m_modules->setCurrentCell(row, 0);
    m_removeModule->setEnabled(m_modules->currentRow() >= 0);
}

void HarnessPanel::commitModules()
{
    HarnessModel *model = m_document->model();
    std::vector<Module> list = model->harness().modules;
    for (int i = 0; i < int(list.size()) && i < m_modules->rowCount(); ++i) {
        if (const QTableWidgetItem *name = m_modules->item(i, 0))
            list[size_t(i)].name = name->text().trimmed();
        if (const QTableWidgetItem *part = m_modules->item(i, 1))
            list[size_t(i)].partNumber = part->text().trimmed();
    }
    if (list != model->harness().modules)
        m_document->undoStack()->push(new SetModulesCommand(model, std::move(list), tr("Edit module")));
}

} // namespace tbh::app
