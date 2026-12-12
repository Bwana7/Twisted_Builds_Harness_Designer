// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "calc/Bulkhead.h"
#include "commands/EditOps.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QSpinBox;

namespace tbh::app {

// Insert Bulkhead: where on the selected layout segment, which panel and modules, which
// connector families; the preview shows the housings and contacts chosen for every wire
// through the segment (calc::planBulkhead) and why a wire fits none. OK applies it.
class BulkheadDialog : public QDialog
{
    Q_OBJECT

public:
    // With the vehicle package, where the segment's route goes through a panel the panel and
    // position default to that crossing: the one through `preferredPanel`, else the first.
    BulkheadDialog(HarnessModel *model, const QString &segmentId, const vehicle::Package *package = nullptr,
                   const QString &preferredPanel = {}, QWidget *parent = nullptr);

    const calc::BulkheadPlan &plan() const { return m_plan; }
    BulkheadPlacement placement() const;

private:
    void replan();
    // What a segment end is: its connector, splice or lead, else the items its wires reach.
    QString sideName(const QString &nodeId, const std::vector<WireEnd> &ends) const;

    HarnessModel *m_model;
    QString m_segmentId;
    QString m_nameA; // what the segment's ends are, e.g. a connector label
    QString m_nameB;
    std::vector<QString> m_wireIds;
    calc::BulkheadPlan m_plan;
    QLabel *m_summary;
    QLineEdit *m_panel;
    QLineEdit *m_distance;
    QComboBox *m_receptacleSide;
    QComboBox *m_moduleA;
    QComboBox *m_moduleB;
    QCheckBox *m_panelMount;
    QSpinBox *m_spares;
    QListWidget *m_families;
    QPlainTextEdit *m_preview;
    std::optional<double> m_vehicleAlongMm; // the crossing in the vehicle, along the route
    QString m_vehicleDistanceText;          // the position shown for it
    QDialogButtonBox *m_buttons;
};

} // namespace tbh::app
