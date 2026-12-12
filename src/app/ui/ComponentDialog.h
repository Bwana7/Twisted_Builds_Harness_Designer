// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/Harness.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QDoubleSpinBox;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace tbh::app {

// Adds or edits a component being put into the vehicle: what it is (or the library part it
// starts from), its outside size and mounting flanges with where the size comes from and
// whether it was measured, its ports (connectors, vacuum fittings, service sockets) with the
// face and spot each sits on and the harness connector plugged into each, and mounting notes.
// Its place in the vehicle is kept. "Save to Library" keeps the part (without the harness's
// connectors) for other projects.
class ComponentDialog : public QDialog
{
    Q_OBJECT

public:
    ComponentDialog(const Harness &harness, const Library &library, const Component &component,
                    QWidget *parent = nullptr);

    Component component() const;
    // What "Save to Library" saves: the part as entered, its ports without connectors.
    ComponentPart part() const;
    // Fills the fields from a library part; ports with the same name keep their connector.
    void applyPart(const ComponentPart &part);
    QTableWidget *portTable() const { return m_ports; }
    void addPort();

signals:
    void saveToLibraryRequested(const tbh::ComponentPart &part);

private:
    void setPortRow(int row, const ComponentPort &port);
    ComponentPort portAt(int row) const;
    void refreshOk();

    const Harness &m_harness;
    const Library &m_library;
    Component m_component;
    std::vector<ComponentPort> m_rowPorts; // what each row started from (id, extra)
    Units m_units;
    QComboBox *m_fromLibrary;
    QLineEdit *m_name;
    QLineEdit *m_partNumber;
    QLineEdit *m_manufacturer;
    QDoubleSpinBox *m_size[3];
    QDoubleSpinBox *m_flange;
    QLineEdit *m_sizeSource;
    QCheckBox *m_confirmed;
    QTableWidget *m_ports;
    QLineEdit *m_mounting;
    QPlainTextEdit *m_notes;
    QPushButton *m_save;
    QDialogButtonBox *m_buttons;
};

} // namespace tbh::app
