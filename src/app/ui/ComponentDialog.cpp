// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ComponentDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace tbh::app {

ComponentDialog::ComponentDialog(const Harness &harness, const Component &component, QWidget *parent)
    : QDialog(parent)
    , m_component(component)
    , m_units(harness.info.units)
    , m_name(new QLineEdit(component.name, this))
    , m_partNumber(new QLineEdit(component.partNumber, this))
    , m_sizeSource(new QLineEdit(component.sizeSource, this))
    , m_confirmed(new QCheckBox(tr("Measured on the part [CONFIRMED]"), this))
    , m_connectors(new QListWidget(this))
    , m_face(new QComboBox(this))
    , m_notes(new QPlainTextEdit(component.notes, this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
{
    setWindowTitle(component.name.isEmpty() ? tr("Add Component") : tr("Edit Component"));
    m_name->setPlaceholderText(tr("e.g. ECU"));
    m_partNumber->setPlaceholderText(tr("e.g. the maker's model number"));

    // Size in the harness's units; stored in millimeters.
    auto *sizeRow = new QHBoxLayout;
    const double sizes[3] = {component.sizeMm.x, component.sizeMm.y, component.sizeMm.z};
    const QString names[3] = {tr("Length"), tr("Width"), tr("Height")};
    for (int i = 0; i < 3; ++i) {
        auto *spin = new QDoubleSpinBox(this);
        spin->setDecimals(m_units == Units::Inches ? 2 : 1);
        spin->setRange(0, mmToUnits(5000, m_units));
        spin->setValue(mmToUnits(sizes[i], m_units));
        spin->setSuffix(u' ' + unitsSymbol(m_units));
        spin->setAccessibleName(names[i]);
        spin->setToolTip(i == 2 ? tr("Height: away from the surface it mounts on.") : names[i]);
        m_size[i] = spin;
        sizeRow->addWidget(new QLabel(names[i].left(1) + u':', this));
        sizeRow->addWidget(spin, 1);
        connect(spin, &QDoubleSpinBox::valueChanged, this, &ComponentDialog::refreshOk);
    }
    m_sizeSource->setPlaceholderText(tr("Where the size comes from, e.g. the maker's drawing"));
    m_confirmed->setChecked(component.sizeConfirmed);
    m_confirmed->setToolTip(tr("Leave off for sizes from documents, which stay [VERIFY] until measured."));

    // Connectors: those on another component are shown but cannot be taken.
    std::vector<const Connector *> connectors;
    for (const Connector &c : harness.connectors)
        connectors.push_back(&c);
    std::stable_sort(connectors.begin(), connectors.end(),
                     [](const Connector *a, const Connector *b) { return a->label.localeAwareCompare(b->label) < 0; });
    for (const Connector *c : connectors) {
        QString on;
        for (const Component &other : harness.components) {
            if (other.id != component.id
                && std::find(other.connectorIds.begin(), other.connectorIds.end(), c->id) != other.connectorIds.end())
                on = other.name;
        }
        auto *item = new QListWidgetItem(on.isEmpty() ? c->label : tr("%1 (on %2)").arg(c->label, on), m_connectors);
        item->setData(Qt::UserRole, c->id);
        const bool mine =
            std::find(component.connectorIds.begin(), component.connectorIds.end(), c->id) != component.connectorIds.end();
        item->setFlags(on.isEmpty() ? Qt::ItemIsEnabled | Qt::ItemIsUserCheckable : Qt::NoItemFlags);
        item->setCheckState(mine ? Qt::Checked : Qt::Unchecked);
    }
    m_connectors->setAccessibleName(tr("Connectors on it"));
    m_connectors->setMinimumHeight(120);
    m_face->addItem(tr("End (length direction)"), int(ComponentFace::End));
    m_face->addItem(tr("Other end"), int(ComponentFace::OtherEnd));
    m_face->addItem(tr("Side (width direction)"), int(ComponentFace::Side));
    m_face->addItem(tr("Top (away from the mounting surface)"), int(ComponentFace::Top));
    m_face->setCurrentIndex(m_face->findData(int(component.connectorFace)));
    m_face->setAccessibleName(tr("Connectors sit on"));
    m_notes->setMaximumHeight(60);

    auto *form = new QFormLayout;
    form->addRow(tr("&Name:"), m_name);
    form->addRow(tr("&Part number:"), m_partNumber);
    auto *sizeLabel = new QLabel(tr("&Size:"), this);
    sizeLabel->setBuddy(m_size[0]);
    form->addRow(sizeLabel, sizeRow);
    form->addRow(tr("Size &from:"), m_sizeSource);
    form->addRow(QString(), m_confirmed);
    form->addRow(tr("&Connectors on it:"), m_connectors);
    form->addRow(tr("Connectors sit on &the:"), m_face);
    form->addRow(tr("N&otes:"), m_notes);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &ComponentDialog::refreshOk);
    refreshOk();
}

void ComponentDialog::refreshOk()
{
    bool ok = !m_name->text().trimmed().isEmpty();
    for (QDoubleSpinBox *spin : m_size)
        ok = ok && spin->value() > 0;
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
}

Component ComponentDialog::component() const
{
    Component c = m_component;
    c.name = m_name->text().trimmed();
    c.partNumber = m_partNumber->text().trimmed();
    c.sizeMm = {unitsToMm(m_size[0]->value(), m_units), unitsToMm(m_size[1]->value(), m_units),
                unitsToMm(m_size[2]->value(), m_units)};
    c.sizeSource = m_sizeSource->text().trimmed();
    c.sizeConfirmed = m_confirmed->isChecked();
    c.connectorIds.clear();
    for (int i = 0; i < m_connectors->count(); ++i) {
        const QListWidgetItem *item = m_connectors->item(i);
        if (item->checkState() == Qt::Checked)
            c.connectorIds.push_back(item->data(Qt::UserRole).toString());
    }
    c.connectorFace = ComponentFace(m_face->currentData().toInt());
    c.notes = m_notes->toPlainText().trimmed();
    return c;
}

} // namespace tbh::app
