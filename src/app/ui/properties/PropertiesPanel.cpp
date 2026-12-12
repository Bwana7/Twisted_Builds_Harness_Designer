// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/properties/PropertiesPanel.h"
#include "Document.h"
#include <QVBoxLayout>
#include <QFormLayout>
#include <QComboBox>
#include "ui/properties/PanelWidgets.h"
#include "commands/EditOps.h"

#include "SelectionModel.h"
#include "ui/properties/CablePanel.h"
#include "ui/properties/HarnessPanel.h"
#include "ui/properties/ConnectorPanel.h"
#include "ui/properties/LayoutPanels.h"
#include "ui/properties/WirePanel.h"

#include <QLabel>

namespace tbh::app {

PropertiesPanel::PropertiesPanel(Document *document, SelectionModel *selection, QWidget *parent)
    : QStackedWidget(parent)
    , m_document(document)
    , m_selection(selection)
    , m_harness(new HarnessPanel(document, this))
    , m_connector(new ConnectorPanel(document, this))
    , m_wires(new WirePanel(document, this))
    , m_cable(new CablePanel(document, this))
    , m_splice(new SplicePanel(document, this))
    , m_freeEnd(new FreeEndEditor(document, this))
    , m_segment(new SegmentPanel(document, this))
    , m_node(new LayoutNodePanel(document, this))
    , m_accessory(new AccessoryPanel(document, this))
    , m_mixed(new QLabel(this))
    , m_multi(new QWidget(this))
    , m_multiText(new QLabel(m_multi))
    , m_multiModule(new QComboBox(m_multi))
{
    m_multiText->setAlignment(Qt::AlignCenter);
    m_multiModule->setAccessibleName(tr("Module of the selected items"));
    m_multiModule->setToolTip(tr("Puts the selected connectors, splices and leads in this module."));
    auto *multiForm = new QFormLayout;
    multiForm->addRow(tr("Mod&ule:"), m_multiModule);
    auto *multiLayout = new QVBoxLayout(m_multi);
    multiLayout->addWidget(m_multiText);
    multiLayout->addLayout(multiForm);
    multiLayout->addStretch();
    connect(m_multiModule, &QComboBox::activated, this, [this] {
        const QVariant data = m_multiModule->currentData();
        if (!data.isValid())
            return; // "(multiple)"
        const Selection &s = m_selection->selection();
        if (auto command = setModule(m_document->model(), s.connectors, s.splices, s.freeEnds, data.toString()))
            m_document->undoStack()->push(command.release());
    });
    for (auto signal : {&HarnessModel::modulesChanged, &HarnessModel::harnessReset})
        connect(document->model(), signal, this, &PropertiesPanel::refreshMultiModule);
    connect(document->model(), &HarnessModel::entityChanged, this, &PropertiesPanel::refreshMultiModule);
    m_mixed->setAlignment(Qt::AlignCenter);
    m_mixed->setEnabled(false);
    for (QWidget *page : {static_cast<QWidget *>(m_harness), static_cast<QWidget *>(m_connector),
                          static_cast<QWidget *>(m_wires), static_cast<QWidget *>(m_cable),
                          static_cast<QWidget *>(m_splice),
                          static_cast<QWidget *>(m_freeEnd),
                          static_cast<QWidget *>(m_segment), static_cast<QWidget *>(m_node),
                          static_cast<QWidget *>(m_accessory),
                          static_cast<QWidget *>(m_mixed), m_multi})
        addWidget(page);
    connect(selection, &SelectionModel::selectionChanged, this, &PropertiesPanel::update);
    update();
}

void PropertiesPanel::update()
{
    const Selection &s = m_selection->selection();
    const qsizetype items = s.connectors.size() + s.splices.size() + s.freeEnds.size();
    const qsizetype layoutItems = s.layoutNodes.size() + s.layoutSegments.size() + s.accessories.size();
    const qsizetype total = items + s.wires.size() + layoutItems;
    if (s.isEmpty()) {
        setCurrentWidget(m_harness);
    } else if (s.cables.size() == 1 && total == 0) {
        m_cable->setCable(*s.cables.begin());
        setCurrentWidget(m_cable);
    } else if (total == 0) { // several cables
        m_mixed->setText(tr("%n item(s) selected", nullptr, int(s.cables.size())));
        setCurrentWidget(m_mixed);
    } else if (s.layoutSegments.size() == 1 && total == 1) {
        m_segment->setSegment(*s.layoutSegments.begin());
        setCurrentWidget(m_segment);
    } else if (s.accessories.size() == 1 && total == 1) {
        m_accessory->setAccessory(*s.accessories.begin());
        setCurrentWidget(m_accessory);
    } else if (s.layoutNodes.size() == 1 && total == 1) {
        m_node->setNode(*s.layoutNodes.begin());
        setCurrentWidget(m_node);
    } else if (layoutItems > 0) {
        m_mixed->setText(tr("%n item(s) selected", nullptr, int(total)));
        setCurrentWidget(m_mixed);
    } else if (s.connectors.size() == 1 && items == 1 && s.wires.isEmpty()) {
        m_connector->setConnector(*s.connectors.begin());
        setCurrentWidget(m_connector);
    } else if (s.splices.size() == 1 && items == 1 && s.wires.isEmpty()) {
        m_splice->setSplice(*s.splices.begin());
        setCurrentWidget(m_splice);
    } else if (s.freeEnds.size() == 1 && items == 1 && s.wires.isEmpty()) {
        m_freeEnd->setFreeEnd(*s.freeEnds.begin());
        setCurrentWidget(m_freeEnd);
    } else if (items == 0) {
        m_wires->setWires(s.wires);
        setCurrentWidget(m_wires);
    } else {
        m_multiText->setText(tr("%n item(s) selected", nullptr, int(items + s.wires.size())));
        refreshMultiModule();
        setCurrentWidget(m_multi);
    }
}

void PropertiesPanel::refreshMultiModule()
{
    const Selection &s = m_selection->selection();
    const Harness &h = m_document->model()->harness();
    QSet<QString> ids;
    for (const Connector &c : h.connectors) {
        if (s.connectors.contains(c.id))
            ids.insert(c.moduleId);
    }
    for (const Splice &sp : h.splices) {
        if (s.splices.contains(sp.id))
            ids.insert(sp.moduleId);
    }
    for (const FreeEnd &f : h.freeEnds) {
        if (s.freeEnds.contains(f.id))
            ids.insert(f.moduleId);
    }
    fillModuleCombo(m_multiModule, h, ids.size() == 1 ? *ids.begin() : QString(), ids.size() > 1);
}

} // namespace tbh::app
