// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ComponentDialog.h"

#include "ui/Format.h"

#include "calc/VehicleFit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace tbh::app {

namespace {

enum Column { Name, Kind, Face, Across, Up, Measured, Plugged, PartNumber, Notes, ColumnCount };

QString faceName(ComponentFace face)
{
    switch (face) {
    case ComponentFace::End:
        return ComponentDialog::tr("End");
    case ComponentFace::OtherEnd:
        return ComponentDialog::tr("Other end");
    case ComponentFace::Side:
        return ComponentDialog::tr("Side");
    case ComponentFace::OtherSide:
        return ComponentDialog::tr("Other side");
    case ComponentFace::Top:
        return ComponentDialog::tr("Top");
    case ComponentFace::Bottom:
        return ComponentDialog::tr("Bottom");
    }
    return {};
}

QString kindName(PortKind kind)
{
    switch (kind) {
    case PortKind::Connector:
        return ComponentDialog::tr("Connector");
    case PortKind::Vacuum:
        return ComponentDialog::tr("Vacuum / pressure");
    case PortKind::Service:
        return ComponentDialog::tr("Service socket");
    case PortKind::Other:
        return ComponentDialog::tr("Other");
    }
    return {};
}

// A spot on a face may be either side of its center: negative numbers are fine.
std::optional<double> parseOffset(const QString &text, Units units)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    bool ok = false;
    double value = QLocale().toDouble(trimmed, &ok);
    if (!ok)
        value = QLocale::c().toDouble(trimmed, &ok);
    return ok ? std::optional(unitsToMm(value, units)) : std::nullopt;
}

} // namespace

ComponentDialog::ComponentDialog(const Harness &harness, const Library &library, const Component &component,
                                 QWidget *parent)
    : QDialog(parent)
    , m_harness(harness)
    , m_library(library)
    , m_component(component)
    , m_units(harness.info.units)
    , m_fromLibrary(new QComboBox(this))
    , m_name(new QLineEdit(component.name, this))
    , m_partNumber(new QLineEdit(component.partNumber, this))
    , m_manufacturer(new QLineEdit(component.manufacturer, this))
    , m_flange(new QDoubleSpinBox(this))
    , m_sizeSource(new QLineEdit(component.sizeSource, this))
    , m_confirmed(new QCheckBox(tr("Measured on the part [CONFIRMED]"), this))
    , m_ports(new QTableWidget(0, ColumnCount, this))
    , m_mounting(new QLineEdit(component.mountingNotes, this))
    , m_notes(new QPlainTextEdit(component.notes, this))
    , m_save(new QPushButton(tr("Save to &Library"), this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
{
    setWindowTitle(component.name.isEmpty() ? tr("Add Component") : tr("Edit Component"));
    resize(1100, 680);

    m_fromLibrary->addItem(tr("(not from the library)"), QString());
    for (const ComponentPart &p : library.componentParts) {
        const QString title = p.description.isEmpty() ? p.partNumber : tr("%1 (%2)").arg(p.description, p.partNumber);
        m_fromLibrary->addItem(title, p.partNumber);
    }
    m_fromLibrary->setCurrentIndex(std::max(0, m_fromLibrary->findData(component.partNumber)));
    m_fromLibrary->setToolTip(tr("Start from a component in the parts library: its size, ports and notes are "
                                 "filled in. Connectors you plugged into ports of the same name stay."));
    connect(m_fromLibrary, &QComboBox::activated, this, [this](int index) {
        if (const ComponentPart *p = m_library.componentPart(m_fromLibrary->itemData(index).toString()))
            applyPart(*p);
    });
    m_name->setPlaceholderText(tr("e.g. ECU"));
    m_partNumber->setPlaceholderText(tr("the maker's model or part number; the library key"));

    // Sizes in the harness's units; stored in millimeters.
    auto *sizeRow = new QHBoxLayout;
    const double sizes[3] = {component.sizeMm.x, component.sizeMm.y, component.sizeMm.z};
    const QString names[3] = {tr("Length"), tr("Width"), tr("Height")};
    auto spinFor = [this](QDoubleSpinBox *spin, double mm) {
        spin->setDecimals(m_units == Units::Inches ? 2 : 1);
        spin->setRange(0, mmToUnits(5000, m_units));
        spin->setValue(mmToUnits(mm, m_units));
        spin->setSuffix(u' ' + unitsSymbol(m_units));
    };
    for (int i = 0; i < 3; ++i) {
        auto *spin = new QDoubleSpinBox(this);
        spinFor(spin, sizes[i]);
        spin->setAccessibleName(names[i]);
        spin->setToolTip(i == 2 ? tr("Height: away from the surface it mounts on.") : names[i]);
        m_size[i] = spin;
        sizeRow->addWidget(new QLabel(names[i].left(1) + u':', this));
        sizeRow->addWidget(spin, 1);
        connect(spin, &QDoubleSpinBox::valueChanged, this, &ComponentDialog::refreshOk);
    }
    spinFor(m_flange, component.flangeLengthMm.value_or(0));
    m_flange->setSpecialValueText(tr("no flanges"));
    m_flange->setAccessibleName(tr("Length with mounting flanges"));
    m_flange->setToolTip(tr("Overall length with the mounting flanges, if it is longer than the body."));
    m_sizeSource->setPlaceholderText(tr("Where the size comes from: document, page, link"));
    m_confirmed->setChecked(component.sizeConfirmed);
    m_confirmed->setToolTip(tr("Leave off for sizes from documents, which stay [VERIFY] until measured."));

    // Ports.
    m_ports->setHorizontalHeaderLabels({tr("Name"), tr("Kind"), tr("Face"), tr("Across (%1)").arg(unitsSymbol(m_units)),
                                        tr("Up (%1)").arg(unitsSymbol(m_units)), tr("Measured"), tr("Plugged in"),
                                        tr("Part number"), tr("Notes")});
    m_ports->setAccessibleName(tr("Ports"));
    m_ports->setToolTip(tr("Each connection on the component: the face it is on, and where on that face from its "
                           "center. Stand facing that face with the top of the component up: Across is how far "
                           "right of center (left is negative), Up how far above center, toward the top (below is "
                           "negative). Empty spots spread evenly. Tick Measured once you have measured it on the "
                           "part."));
    m_ports->horizontalHeader()->setSectionResizeMode(Notes, QHeaderView::Stretch);
    m_ports->verticalHeader()->setVisible(false);
    for (const ComponentPort &port : component.ports) {
        m_ports->insertRow(m_ports->rowCount());
        m_rowPorts.push_back(port);
        setPortRow(m_ports->rowCount() - 1, port);
    }
    const std::pair<int, int> widths[] = {{Name, 150}, {Kind, 140}, {Face, 105}, {Across, 85}, {Up, 75},
                                          {Measured, 75}, {Plugged, 130}, {PartNumber, 110}};
    for (const auto &[column, width] : widths)
        m_ports->setColumnWidth(column, width);
    connect(m_ports, &QTableWidget::itemChanged, this, &ComponentDialog::refreshOk);
    auto *portButtons = new QHBoxLayout;
    auto *add = new QToolButton(this);
    add->setText(tr("Add Port"));
    connect(add, &QToolButton::clicked, this, &ComponentDialog::addPort);
    auto *remove = new QToolButton(this);
    remove->setText(tr("Remove Port"));
    connect(remove, &QToolButton::clicked, this, [this] {
        const int row = m_ports->currentRow();
        if (row < 0)
            return;
        m_ports->removeRow(row);
        m_rowPorts.erase(m_rowPorts.begin() + row);
        refreshOk();
    });
    portButtons->addWidget(add);
    portButtons->addWidget(remove);
    portButtons->addStretch();
    m_mounting->setPlaceholderText(tr("e.g. the maker's limits on temperature, water, orientation"));
    m_notes->setMaximumHeight(60);

    auto *form = new QFormLayout;
    form->addRow(tr("&From library:"), m_fromLibrary);
    form->addRow(tr("&Name:"), m_name);
    form->addRow(tr("&Part number:"), m_partNumber);
    form->addRow(tr("Ma&ker:"), m_manufacturer);
    auto *sizeLabel = new QLabel(tr("&Size:"), this);
    sizeLabel->setBuddy(m_size[0]);
    form->addRow(sizeLabel, sizeRow);
    form->addRow(tr("Wit&h flanges:"), m_flange);
    form->addRow(tr("Size f&rom:"), m_sizeSource);
    form->addRow(QString(), m_confirmed);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    auto *portsLabel = new QLabel(tr("P&orts:"), this);
    portsLabel->setBuddy(m_ports);
    layout->addWidget(portsLabel);
    layout->addWidget(m_ports, 1);
    layout->addLayout(portButtons);
    auto *lower = new QFormLayout;
    lower->addRow(tr("&Mounting:"), m_mounting);
    lower->addRow(tr("No&tes:"), m_notes);
    layout->addLayout(lower);
    m_buttons->addButton(m_save, QDialogButtonBox::ActionRole);
    m_save->setToolTip(tr("Keep this component (its size, ports and notes; not the harness's connectors) in your "
                          "parts library, under its part number."));
    layout->addWidget(m_buttons);
    connect(m_save, &QPushButton::clicked, this, [this] { emit saveToLibraryRequested(part()); });
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &ComponentDialog::refreshOk);
    connect(m_partNumber, &QLineEdit::textChanged, this, &ComponentDialog::refreshOk);
    refreshOk();
}

void ComponentDialog::setPortRow(int row, const ComponentPort &port)
{
    const QSignalBlocker block(m_ports);
    m_ports->setItem(row, Name, new QTableWidgetItem(port.name));
    auto *kind = new QComboBox(m_ports);
    for (PortKind k : {PortKind::Connector, PortKind::Vacuum, PortKind::Service, PortKind::Other})
        kind->addItem(kindName(k), int(k));
    kind->setCurrentIndex(kind->findData(int(port.kind)));
    m_ports->setCellWidget(row, Kind, kind);
    auto *face = new QComboBox(m_ports);
    face->addItem(tr("not known"), -1);
    for (ComponentFace f : {ComponentFace::End, ComponentFace::OtherEnd, ComponentFace::Side, ComponentFace::OtherSide,
                            ComponentFace::Top, ComponentFace::Bottom})
        face->addItem(faceName(f), int(f));
    face->setCurrentIndex(face->findData(port.face ? int(*port.face) : -1));
    m_ports->setCellWidget(row, Face, face);
    auto length = [this](const std::optional<double> &mm) {
        return mm ? formatLength(*mm, m_units, false) : QString();
    };
    // Shown as right of center as you face the face; stored along the box's axis.
    const double right = calc::faceAxes(port.face.value_or(ComponentFace::End)).acrossRight;
    m_ports->setItem(row, Across, new QTableWidgetItem(length(port.acrossMm ? std::optional(*port.acrossMm * right)
                                                                            : std::nullopt)));
    m_ports->setItem(row, Up, new QTableWidgetItem(length(port.upMm)));
    auto *measured = new QTableWidgetItem;
    measured->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    measured->setCheckState(port.positionConfirmed ? Qt::Checked : Qt::Unchecked);
    m_ports->setItem(row, Measured, measured);
    // The harness connectors free to plug in here: on no other component.
    auto *plugged = new QComboBox(m_ports);
    plugged->addItem(tr("(none)"), QString());
    std::vector<const Connector *> connectors;
    for (const Connector &c : m_harness.connectors) {
        bool elsewhere = false;
        for (const Component &other : m_harness.components) {
            if (other.id == m_component.id)
                continue;
            for (const ComponentPort &p : other.ports)
                elsewhere = elsewhere || p.connectorId == c.id;
        }
        if (!elsewhere)
            connectors.push_back(&c);
    }
    std::stable_sort(connectors.begin(), connectors.end(),
                     [](const Connector *a, const Connector *b) { return a->label.localeAwareCompare(b->label) < 0; });
    for (const Connector *c : connectors)
        plugged->addItem(c->label, c->id);
    plugged->setCurrentIndex(std::max(0, plugged->findData(port.connectorId)));
    m_ports->setCellWidget(row, Plugged, plugged);
    connect(plugged, &QComboBox::currentIndexChanged, this, &ComponentDialog::refreshOk);
    m_ports->setItem(row, PartNumber, new QTableWidgetItem(port.partNumber));
    auto *notes = new QTableWidgetItem(port.notes);
    notes->setToolTip(port.notes);
    m_ports->setItem(row, Notes, notes);
}

ComponentPort ComponentDialog::portAt(int row) const
{
    ComponentPort p = m_rowPorts[size_t(row)];
    p.name = m_ports->item(row, Name)->text().trimmed();
    p.kind = PortKind(static_cast<QComboBox *>(m_ports->cellWidget(row, Kind))->currentData().toInt());
    const int face = static_cast<QComboBox *>(m_ports->cellWidget(row, Face))->currentData().toInt();
    p.face = face < 0 ? std::nullopt : std::optional(ComponentFace(face));
    p.acrossMm = parseOffset(m_ports->item(row, Across)->text(), m_units);
    if (p.acrossMm)
        *p.acrossMm *= calc::faceAxes(p.face.value_or(ComponentFace::End)).acrossRight;
    p.upMm = parseOffset(m_ports->item(row, Up)->text(), m_units);
    p.positionConfirmed = m_ports->item(row, Measured)->checkState() == Qt::Checked;
    p.connectorId = static_cast<QComboBox *>(m_ports->cellWidget(row, Plugged))->currentData().toString();
    p.partNumber = m_ports->item(row, PartNumber)->text().trimmed();
    p.notes = m_ports->item(row, Notes)->text().trimmed();
    return p;
}

void ComponentDialog::addPort()
{
    QSet<QString> ids;
    for (const ComponentPort &p : m_rowPorts)
        ids.insert(p.id);
    ComponentPort port;
    for (int n = 1; port.id.isEmpty() || ids.contains(port.id); ++n)
        port.id = QStringLiteral("port%1").arg(n);
    port.name = tr("Port %1").arg(m_ports->rowCount() + 1);
    m_ports->insertRow(m_ports->rowCount());
    m_rowPorts.push_back(port);
    setPortRow(m_ports->rowCount() - 1, port);
    m_ports->setCurrentCell(m_ports->rowCount() - 1, Name);
    refreshOk();
}

void ComponentDialog::applyPart(const ComponentPart &part)
{
    std::vector<ComponentPort> previous;
    for (int row = 0; row < m_ports->rowCount(); ++row)
        previous.push_back(portAt(row));
    if (m_name->text().trimmed().isEmpty())
        m_name->setText(part.partNumber); // short, for the label in the view; rename freely
    m_partNumber->setText(part.partNumber);
    m_manufacturer->setText(part.manufacturer);
    const double sizes[3] = {part.sizeMm.x, part.sizeMm.y, part.sizeMm.z};
    for (int i = 0; i < 3; ++i)
        m_size[i]->setValue(mmToUnits(sizes[i], m_units));
    m_flange->setValue(mmToUnits(part.flangeLengthMm.value_or(0), m_units));
    m_sizeSource->setText(part.source);
    m_confirmed->setChecked(part.sizeConfirmed);
    m_mounting->setText(part.mountingNotes);
    m_ports->setRowCount(0);
    m_rowPorts.clear();
    for (ComponentPort port : part.ports) {
        for (const ComponentPort &old : previous) {
            if (old.name == port.name)
                port.connectorId = old.connectorId;
        }
        m_ports->insertRow(m_ports->rowCount());
        m_rowPorts.push_back(port);
        setPortRow(m_ports->rowCount() - 1, port);
    }
    m_fromLibrary->setCurrentIndex(std::max(0, m_fromLibrary->findData(part.partNumber)));
    refreshOk();
}

void ComponentDialog::refreshOk()
{
    bool ok = !m_name->text().trimmed().isEmpty();
    for (QDoubleSpinBox *spin : m_size)
        ok = ok && spin->value() > 0;
    // Each harness connector in one port at most, and every port named.
    QSet<QString> plugged;
    QString problem;
    for (int row = 0; row < m_ports->rowCount(); ++row) {
        if (!m_ports->item(row, Name) || !m_ports->cellWidget(row, Plugged))
            continue;
        if (m_ports->item(row, Name)->text().trimmed().isEmpty())
            problem = tr("Every port needs a name.");
        for (int column : {int(Across), int(Up)}) {
            const QString text = m_ports->item(row, column) ? m_ports->item(row, column)->text() : QString();
            if (!text.trimmed().isEmpty() && !parseOffset(text, m_units))
                problem = tr("\"%1\" is not a number.").arg(text.trimmed());
        }
        const QString id = static_cast<QComboBox *>(m_ports->cellWidget(row, Plugged))->currentData().toString();
        if (!id.isEmpty() && plugged.contains(id))
            problem = tr("A connector is plugged into two ports.");
        plugged.insert(id);
    }
    QPushButton *okButton = m_buttons->button(QDialogButtonBox::Ok);
    okButton->setEnabled(ok && problem.isEmpty());
    okButton->setToolTip(problem);
    m_save->setEnabled(ok && problem.isEmpty() && !m_partNumber->text().trimmed().isEmpty());
}

Component ComponentDialog::component() const
{
    Component c = m_component;
    c.name = m_name->text().trimmed();
    c.partNumber = m_partNumber->text().trimmed();
    c.manufacturer = m_manufacturer->text().trimmed();
    c.sizeMm = {unitsToMm(m_size[0]->value(), m_units), unitsToMm(m_size[1]->value(), m_units),
                unitsToMm(m_size[2]->value(), m_units)};
    c.flangeLengthMm = m_flange->value() > 0 ? std::optional(unitsToMm(m_flange->value(), m_units)) : std::nullopt;
    c.sizeSource = m_sizeSource->text().trimmed();
    c.sizeConfirmed = m_confirmed->isChecked();
    c.ports.clear();
    for (int row = 0; row < m_ports->rowCount(); ++row)
        c.ports.push_back(portAt(row));
    c.mountingNotes = m_mounting->text().trimmed();
    c.notes = m_notes->toPlainText().trimmed();
    return c;
}

ComponentPart ComponentDialog::part() const
{
    const Component c = component();
    ComponentPart p;
    if (const ComponentPart *existing = m_library.componentPart(c.partNumber))
        p = *existing; // keep what this dialog does not show (description, extra keys)
    p.partNumber = c.partNumber;
    p.manufacturer = c.manufacturer;
    if (p.description.isEmpty())
        p.description = c.name;
    p.sizeMm = c.sizeMm;
    p.flangeLengthMm = c.flangeLengthMm;
    p.source = c.sizeSource;
    p.sizeConfirmed = c.sizeConfirmed;
    p.ports = c.ports;
    for (ComponentPort &port : p.ports)
        port.connectorId.clear();
    p.mountingNotes = c.mountingNotes;
    return p;
}

} // namespace tbh::app
