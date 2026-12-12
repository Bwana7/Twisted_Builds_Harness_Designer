// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/Harness.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QDoubleSpinBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;

namespace tbh::app {

// Adds or edits a component being put into the vehicle: its name and part number, its
// outside size (with where the size comes from, and whether it was measured on the part),
// the connectors mounted on it and the face they sit on. Its place in the vehicle is kept.
class ComponentDialog : public QDialog
{
    Q_OBJECT

public:
    ComponentDialog(const Harness &harness, const Component &component, QWidget *parent = nullptr);

    Component component() const;

private:
    void refreshOk();

    Component m_component;
    Units m_units;
    QLineEdit *m_name;
    QLineEdit *m_partNumber;
    QDoubleSpinBox *m_size[3];
    QLineEdit *m_sizeSource;
    QCheckBox *m_confirmed;
    QListWidget *m_connectors;
    QComboBox *m_face;
    QPlainTextEdit *m_notes;
    QDialogButtonBox *m_buttons;
};

} // namespace tbh::app
