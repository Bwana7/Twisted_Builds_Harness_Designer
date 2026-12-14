// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/Harness.h"

#include <QWidget>

#include <map>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace tbh::app {

class CommitTextEdit;
class Document;

// Harness-level info and settings (shown when nothing is selected). Every committed
// change is pushed as an undo command.
class HarnessPanel : public QWidget
{
    Q_OBJECT

public:
    explicit HarnessPanel(Document *document, QWidget *parent = nullptr);

private:
    void refresh();
    void commitInfo();
    void commitSettings();
    void refreshModules();
    void commitModules();

    Document *m_document;
    QLineEdit *m_name;
    QLineEdit *m_partNumber;
    QLineEdit *m_revision;
    QLineEdit *m_author;
    QComboBox *m_units;
    CommitTextEdit *m_description;

    QDoubleSpinBox *m_serviceLoop;
    QDoubleSpinBox *m_twistTakeUp;
    QLineEdit *m_rounding;
    QLineEdit *m_maxUntwisted;
    QLineEdit *m_maxSupportSpacing;
    QDoubleSpinBox *m_wasteWire;
    QDoubleSpinBox *m_wasteSleeving;
    QDoubleSpinBox *m_packing;
    QDoubleSpinBox *m_sleevingMargin;
    std::map<EndType, QLineEdit *> m_allowances;
    std::vector<QLabel *> m_unitLabels;
    QTableWidget *m_modules = nullptr; // name, part number
    QPushButton *m_removeModule = nullptr;
};

} // namespace tbh::app
