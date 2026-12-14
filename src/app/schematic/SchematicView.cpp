// SPDX-License-Identifier: GPL-3.0-or-later
#include "schematic/SchematicView.h"

#include "Document.h"
#include "Preferences.h"
#include "SelectionModel.h"
#include "calc/Highlight.h"
#include "calc/WireLength.h"
#include "calc/WireRuns.h"
#include "commands/EditOps.h"
#include "commands/EntityCommands.h"
#include "commands/UndoBatch.h"
#include "io/HarnessJson.h"
#include "layout/LayoutItems.h"
#include "model/Fragment.h"
#include "model/Queries.h"
#include "schematic/SchematicScene.h"
#include "ui/ConnectorEdits.h"
#include "ui/Format.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGraphicsPathItem>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QScrollBar>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace tbh::app {

namespace {

constexpr auto kFragmentMime = "application/x-twisted-harness-fragment";

} // namespace

SchematicView::SchematicView(Document *document, SelectionModel *selection, QWidget *parent)
    : CanvasView(parent)
    , m_document(document)
    , m_selection(selection)
    , m_scene(new SchematicScene(document->model(), selection, this))
{
    setScene(m_scene);
    setAccessibleName(tr("Schematic editor"));
    setAccessibleDescription(tr("Connectors, splices and wires. Press ] or [ to move between items, arrow "
                                "keys to move the selection, F2 to rename, Delete to delete."));
    centerOn(QPointF(400, 300));

    connect(document->model(), &HarnessModel::harnessReset, this, [this] {
        closeEditor();
        cancelWire();
        m_pasteCount = 0;
        fitWhenShown();
    });
    connect(m_scene, &SchematicScene::currentSheetChanged, this, &SchematicView::fitWhenShown);
}

void SchematicView::setTool(Tool tool)
{
    m_tool = tool;
    cancelWire();
    viewport()->setCursor(tool == Tool::Wire ? Qt::CrossCursor : Qt::ArrowCursor);
}

void SchematicView::setSnapToGrid(bool on)
{
    m_scene->setSnapToGrid(on);
}

// ---- mouse --------------------------------------------------------------------

SchematicView::DropTarget SchematicView::targetAt(const QPointF &scenePos) const
{
    DropTarget target;
    for (QGraphicsItem *item : m_scene->items(scenePos)) {
        if (item->type() == ConnectorItemType) {
            auto *connector = static_cast<ConnectorItem *>(item);
            const auto hit = connector->hitTest(connector->mapFromScene(scenePos));
            if (hit.row >= 0) {
                target.connector = connector;
                target.row = hit.row;
                target.end = PinRef{connector->id(), connector->connector().pins[size_t(hit.row)].id};
            }
            return target;
        }
        if (item->type() == SpliceItemType) {
            target.splice = static_cast<SpliceItem *>(item);
            target.end = SpliceRef{target.splice->id()};
            target.lead = target.splice->leadAt(item->mapFromScene(scenePos));
            return target;
        }
        if (item->type() == FreeEndItemType) {
            target.freeEnd = static_cast<FreeEndItem *>(item);
            target.end = FreeEndRef{target.freeEnd->id()};
            target.lead = target.freeEnd->leadAt(item->mapFromScene(scenePos));
            return target;
        }
    }
    return target;
}

WireItem *SchematicView::wireToDragAt(const QPoint &viewPos) const
{
    const QPointF scenePos = mapToScene(viewPos);
    WireItem *best = nullptr;
    std::optional<qreal> bestDistance;
    for (QGraphicsItem *item : items(viewPos)) { // topmost first: it wins ties
        if (item->type() != WireItemType)
            continue;
        auto *wire = static_cast<WireItem *>(item);
        if (!best)
            best = wire;
        const std::optional<qreal> distance = wire->runDistance(scenePos);
        if (distance && (!bestDistance || *distance < *bestDistance)) {
            best = wire;
            bestDistance = distance;
        }
    }
    return best;
}

bool SchematicView::isLeadAt(const QPointF &scenePos) const
{
    for (QGraphicsItem *item : m_scene->items(scenePos)) {
        if (item->type() == ConnectorItemType) {
            auto *connector = static_cast<ConnectorItem *>(item);
            return connector->hitTest(connector->mapFromScene(scenePos)).part == ConnectorItem::Part::PinStub;
        }
        if (item->type() == SpliceItemType)
            return static_cast<SpliceItem *>(item)->isStubAt(item->mapFromScene(scenePos));
        if (item->type() == FreeEndItemType)
            return static_cast<FreeEndItem *>(item)->isStubAt(item->mapFromScene(scenePos));
    }
    return false;
}

void SchematicView::setHover(const DropTarget &target)
{
    if (m_hoverConnector && m_hoverConnector != target.connector)
        m_hoverConnector->setHoverRow(-1);
    if (m_hoverSplice && m_hoverSplice != target.splice)
        m_hoverSplice->setHighlighted(false);
    if (m_hoverFreeEnd && m_hoverFreeEnd != target.freeEnd)
        m_hoverFreeEnd->setHighlighted(false);
    m_hoverConnector = target.connector;
    m_hoverSplice = target.splice;
    m_hoverFreeEnd = target.freeEnd;
    if (m_hoverConnector)
        m_hoverConnector->setHoverRow(target.row);
    if (m_hoverSplice)
        m_hoverSplice->setHighlighted(true);
    if (m_hoverFreeEnd)
        m_hoverFreeEnd->setHighlighted(true);
}

void SchematicView::mousePressEvent(QMouseEvent *event)
{
    closeEditor();
    if (event->button() == Qt::RightButton) {
        // The scene clears the selection on a press no item accepts (wires do not take
        // right presses), so a right-click on a selected item keeps the whole selection
        // for the context menu.
        if (QGraphicsItem *item = itemAt(event->pos()); item && item->isSelected()) {
            event->accept();
            return;
        }
    }
    if (event->button() != Qt::LeftButton) {
        CanvasView::mousePressEvent(event);
        return;
    }

    const QPointF scenePos = mapToScene(event->pos());
    if (const auto endB = selectedWireEndAt(event->pos())) {
        m_reattachWire = *m_selection->selection().wires.begin();
        m_reattachEndB = *endB;
        m_pressPos = event->pos();
        m_preview = new QGraphicsPathItem;
        m_preview->setPen(QPen(palette().color(QPalette::Highlight), 2, Qt::DashLine));
        m_preview->setZValue(10);
        m_scene->addItem(m_preview);
        return;
    }
    QGraphicsItem *item = itemAt(event->pos());
    if (item && item->type() == NoteItemType) {
        auto *note = static_cast<NoteItem *>(item);
        if (note->isResizeHandleAt(note->mapFromScene(scenePos))) {
            m_resizeNote = note->id();
            m_resizePressScene = scenePos;
            m_resizeStartSize = *note->note().frameSize;
            return;
        }
    }
    if (item && item->type() == ConnectorItemType) {
        auto *connector = static_cast<ConnectorItem *>(item);
        const auto hit = connector->hitTest(connector->mapFromScene(scenePos));
        switch (hit.part) {
        case ConnectorItem::Part::Collapse:
            toggleCollapsed(connector);
            return;
        case ConnectorItem::Part::Minus:
            changePinCount(this, m_document, connector->id(), connector->rowCount() - 1);
            return;
        case ConnectorItem::Part::Plus:
            changePinCount(this, m_document, connector->id(), connector->rowCount() + 1);
            return;
        case ConnectorItem::Part::Count:
            editPinCount(connector->id());
            return;
        case ConnectorItem::Part::PinLabel:
        case ConnectorItem::Part::PinCircuit:
        case ConnectorItem::Part::PinStub:
            if (!(event->modifiers() & Qt::ControlModifier) && !connector->isSelected()) {
                m_scene->clearSelection();
                connector->setSelected(true);
            }
            beginWire(PinRef{connector->id(), connector->connector().pins[size_t(hit.row)].id}, event->pos());
            return;
        default:
            break;
        }
    } else if (item && item->type() == SpliceItemType
               && (m_tool == Tool::Wire || static_cast<SpliceItem *>(item)->isStubAt(item->mapFromScene(scenePos)))) {
        auto *splice = static_cast<SpliceItem *>(item);
        beginWire(SpliceRef{splice->id()}, event->pos(), splice->leadAt(item->mapFromScene(scenePos)));
        return;
    } else if (item && item->type() == FreeEndItemType
               && (m_tool == Tool::Wire || static_cast<FreeEndItem *>(item)->isStubAt(item->mapFromScene(scenePos)))) {
        auto *freeEnd = static_cast<FreeEndItem *>(item);
        beginWire(FreeEndRef{freeEnd->id()}, event->pos(), freeEnd->leadAt(item->mapFromScene(scenePos)));
        return;
    }

    if (item && item->type() == WireItemType) {
        // Wires overlap where they share a pin row or run: grab the one whose vertical run
        // (what a drag moves) is under the mouse, not just the topmost. Raised above the
        // others for the press so the view selects it too.
        WireItem *grabbed = wireToDragAt(event->pos());
        grabbed->setZValue(WireItem::kSelectedZ + 0.1);
        item = grabbed;
    }
    CanvasView::mousePressEvent(event);
    if (item && item->type() == WireItemType)
        item->setZValue(item->isSelected() ? WireItem::kSelectedZ : 0);
    if (item && item->type() == WireItemType && m_tool == Tool::Select
        && !static_cast<WireItem *>(item)->isOffSheet()) {
        auto *wire = static_cast<WireItem *>(item);
        m_routeWire = wire->id();
        m_routeDragging = false;
        m_routePressX = scenePos.x();
        m_routeStartX = wire->runX();
        m_pressPos = event->pos();
        return;
    }
    rememberPressPositions();
}

void SchematicView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_wirePending && !m_wireDrawing
        && (event->pos() - m_pressPos).manhattanLength() >= QApplication::startDragDistance()) {
        m_wireDrawing = true;
        m_preview = new QGraphicsPathItem;
        QPen pen(palette().color(QPalette::Highlight), 2, Qt::DashLine);
        m_preview->setPen(pen);
        m_preview->setZValue(10);
        m_scene->addItem(m_preview);
    }
    if (m_wireDrawing) {
        updateWirePreview(mapToScene(event->pos()));
        return;
    }
    if (m_wirePending)
        return;
    if (!m_resizeNote.isEmpty()) {
        if (NoteItem *note = m_scene->noteItem(m_resizeNote)) {
            QSizeF size = m_resizeStartSize + QSizeF(mapToScene(event->pos()).x() - m_resizePressScene.x(),
                                                     mapToScene(event->pos()).y() - m_resizePressScene.y());
            if (m_scene->snapToGrid()) {
                const QPointF corner = SchematicScene::snapped(note->pos() + QPointF(size.width(), size.height()));
                size = QSizeF(corner.x() - note->pos().x(), corner.y() - note->pos().y());
            }
            note->previewFrameSize(size);
        }
        return;
    }
    if (!m_reattachWire.isEmpty()) {
        const QPointF scenePos = mapToScene(event->pos());
        const DropTarget target = targetAt(scenePos);
        setHover(target);
        const Wire *wire = m_document->model()->find<Wire>(m_reattachWire);
        Anchor end{scenePos, 0};
        const QPointF from = wire ? m_scene->endAnchor(*wire, !m_reattachEndB).point : scenePos;
        if (target.connector)
            end = target.connector->pinAnchor(target.row, from);
        else if (target.splice)
            end = target.splice->anchor(target.lead);
        else if (target.freeEnd)
            end = target.freeEnd->anchor(from, target.lead);
        if (wire)
            m_preview->setPath(WireItem::routePath(m_scene->endAnchor(*wire, !m_reattachEndB), end));
        return;
    }
    if (!m_routeWire.isEmpty() && (event->buttons() & Qt::LeftButton)) {
        if (!m_routeDragging
            && (event->pos() - m_pressPos).manhattanLength() >= QApplication::startDragDistance())
            m_routeDragging = true;
        if (m_routeDragging) {
            if (WireItem *wire = m_scene->wireItem(m_routeWire)) {
                qreal x = m_routeStartX + mapToScene(event->pos()).x() - m_routePressX;
                if (m_scene->snapToGrid())
                    x = SchematicScene::snapped(QPointF(x, 0)).x();
                wire->setRunX(x);
            }
        }
        return;
    }
    if (event->buttons() == Qt::NoButton && m_tool == Tool::Select) {
        const QPointF scenePos = mapToScene(event->pos());
        const QGraphicsItem *item = itemAt(event->pos());
        Qt::CursorShape cursor = Qt::ArrowCursor;
        if (selectedWireEndAt(event->pos()))
            cursor = Qt::SizeAllCursor; // grab handle: drag the end elsewhere
        else if (isLeadAt(scenePos))
            cursor = Qt::CrossCursor;
        else if (item && item->type() == WireItemType)
            cursor = Qt::SizeHorCursor;
        else if (item && item->type() == NoteItemType
                 && static_cast<const NoteItem *>(item)->isResizeHandleAt(item->mapFromScene(scenePos)))
            cursor = Qt::SizeFDiagCursor;
        viewport()->setCursor(cursor);
    }
    CanvasView::mouseMoveEvent(event);
    if (event->buttons() & Qt::LeftButton)
        moveFollowers();
}

void SchematicView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_wirePending && event->button() == Qt::LeftButton) {
        if (m_wireDrawing) {
            finishWire(mapToScene(event->pos()));
        } else {
            // A plain click on a pin row selects that pin (for highlighting).
            const WireEnd start = m_wireStart;
            cancelWire();
            if (const auto *pin = std::get_if<PinRef>(&start)) {
                Selection selection;
                if (event->modifiers() & Qt::ControlModifier)
                    selection = m_selection->selection();
                selection.connectors.insert(pin->connectorId);
                selection.pins.insert(calc::pinKey(pin->connectorId, pin->pinId));
                m_selection->setSelection(selection);
            }
        }
        return;
    }
    if (!m_resizeNote.isEmpty() && event->button() == Qt::LeftButton) {
        const QString id = std::exchange(m_resizeNote, {});
        NoteItem *item = m_scene->noteItem(id);
        const Note *note = m_document->model()->find<Note>(id);
        if (item && note && item->note().frameSize != note->frameSize) {
            Note updated = *note;
            updated.frameSize = item->note().frameSize;
            m_document->undoStack()->push(
                new UpdateEntityCommand<Note>(m_document->model(), updated, tr("Resize outline")));
        }
        return;
    }
    if (!m_reattachWire.isEmpty() && event->button() == Qt::LeftButton) {
        if ((event->pos() - m_pressPos).manhattanLength() < QApplication::startDragDistance())
            cancelWire(); // a click on the end, not a drag
        else
            finishReattach(mapToScene(event->pos()));
        return;
    }
    if (!m_routeWire.isEmpty() && event->button() == Qt::LeftButton) {
        CanvasView::mouseReleaseEvent(event);
        finishRouteDrag();
        return;
    }
    CanvasView::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton) {
        setHover({});
        commitMoves();
    }
}

void SchematicView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        CanvasView::mouseDoubleClickEvent(event);
        return;
    }
    cancelWire();
    const QPointF scenePos = mapToScene(event->pos());
    QGraphicsItem *item = itemAt(event->pos());
    if (!item)
        return;
    switch (item->type()) {
    case ConnectorItemType: {
        auto *connector = static_cast<ConnectorItem *>(item);
        const auto hit = connector->hitTest(connector->mapFromScene(scenePos));
        if (hit.part == ConnectorItem::Part::PinLabel)
            editPinCell(connector->id(), hit.row, 0);
        else if (hit.part == ConnectorItem::Part::PinCircuit)
            editPinCell(connector->id(), hit.row, 1);
        else if (hit.part == ConnectorItem::Part::Title)
            editConnectorTitle(connector->id());
        return;
    }
    case WireItemType:
        if (auto *wire = static_cast<WireItem *>(item); wire->tagRect().contains(scenePos)) {
            goToOtherSheet(wire->id());
            return;
        }
        [[fallthrough]];
    case SpliceItemType:
    case FreeEndItemType:
        m_scene->clearSelection();
        item->setSelected(true);
        renameSelection();
        return;
    case NoteItemType:
        editNote(static_cast<NoteItem *>(item)->id());
        return;
    default:
        return;
    }
}

bool SchematicView::wheelOverItem(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier)
        return false;
    QGraphicsItem *item = itemAt(event->position().toPoint());
    if (!item || item->type() != ConnectorItemType)
        return false;
    auto *connector = static_cast<ConnectorItem *>(item);
    if (!connector->isScrollMode())
        return false;
    const int rows = -event->angleDelta().y() / 40; // 3 rows per notch
    if (rows != 0 && connector->scrollRows(rows))
        m_scene->itemMoved(connector); // re-anchor wires
    return true;
}

void SchematicView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_wirePending || !m_reattachWire.isEmpty()) {
            cancelWire();
        } else if (!m_routeWire.isEmpty()) {
            cancelRouteDrag();
        } else {
            m_scene->clearSelection();
            find({});
        }
        return;
    }
    CanvasView::keyPressEvent(event);
}

// ---- wire drawing ---------------------------------------------------------------

void SchematicView::beginWire(const WireEnd &start, const QPoint &pressPos, WireLead lead)
{
    m_wirePending = true;
    m_wireDrawing = false;
    m_wireStart = start;
    m_wireStartLead = lead;
    m_pressPos = pressPos;
}

Anchor SchematicView::startAnchor(const QPointF &towards) const
{
    if (const auto *pin = std::get_if<PinRef>(&m_wireStart)) {
        if (auto *item = m_scene->connectorItem(pin->connectorId))
            return item->pinAnchor(item->rowOfPin(pin->pinId), towards);
    } else if (const auto *splice = std::get_if<SpliceRef>(&m_wireStart)) {
        if (auto *item = m_scene->spliceItem(splice->spliceId))
            return item->anchor(m_wireStartLead);
    } else if (auto *item = m_scene->freeEndItem(std::get<FreeEndRef>(m_wireStart).freeEndId)) {
        return item->anchor(towards, m_wireStartLead);
    }
    return {};
}

void SchematicView::updateWirePreview(const QPointF &scenePos)
{
    const DropTarget target = targetAt(scenePos);
    setHover(target);
    Anchor end{scenePos, 0};
    if (target.connector)
        end = target.connector->pinAnchor(target.row, startAnchor(scenePos).point);
    else if (target.splice)
        end = target.splice->anchor(target.lead);
    else if (target.freeEnd)
        end = target.freeEnd->anchor(startAnchor(scenePos).point, target.lead);
    m_preview->setPath(WireItem::routePath(startAnchor(end.point), end));
}

void SchematicView::finishWire(const QPointF &scenePos)
{
    const DropTarget target = targetAt(scenePos);
    const WireEnd start = m_wireStart;
    const WireLead startLead = m_wireStartLead;
    cancelWire();
    if (target.end && *target.end == start)
        return; // dropped back on the start

    Wire wire = newWire(start);
    wire.leadA = startLead;
    wire.leadB = target.lead; // Auto on a pin or empty space
    const QString id = wire.id;
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Add wire"));
    // Dropped on empty space: the wire ends in a new flying lead there.
    wire.endB = target.end ? *target.end : WireEnd(addFreeEndAt(FreeEndKind::FlyingLead, scenePos));
    // addWire() also names the wire and copies circuit text to an empty pin at the other end.
    SchematicPlacement drawnOn; // the sheet it is drawn on (its ends may be on others too)
    drawnOn.sheetId = m_scene->currentSheet();
    const QString wireSheet = Schematic::wireSheetKey(wire.id);
    stack->push(addWire(m_document->model(), std::move(wire), {{wireSheet, drawnOn}}, tr("Add wire")).release());
    stack->endMacro();
    Selection selection;
    selection.wires.insert(id);
    m_selection->setSelection(selection);
}

Wire SchematicView::newWire(const WireEnd &start) const
{
    const WireStyle &style = m_document->wireStyle();
    Wire wire;
    wire.id = newId();
    wire.endA = start;
    wire.baseColor = style.baseColor;
    wire.stripeColor = style.stripeColor;
    wire.gauge = style.gauge;
    wire.wireTypeId = style.wireTypeId;
    return wire;
}

void SchematicView::cancelWire()
{
    m_reattachWire.clear();
    m_wirePending = false;
    m_wireDrawing = false;
    delete m_preview;
    m_preview = nullptr;
    setHover({});
}

// ---- re-attach --------------------------------------------------------------------

std::optional<bool> SchematicView::selectedWireEndAt(const QPoint &viewPos) const
{
    const Selection &s = m_selection->selection();
    if (s.wires.size() != 1 || !s.connectors.isEmpty() || !s.splices.isEmpty() || !s.freeEnds.isEmpty())
        return std::nullopt;
    const Wire *wire = m_document->model()->find<Wire>(*s.wires.begin());
    if (!wire)
        return std::nullopt;
    // Generous, so the end handle is easy to hit at any zoom; the nearer end wins.
    constexpr qreal kGrabRadius = 12; // pixels
    std::optional<bool> nearest;
    qreal best = kGrabRadius;
    for (bool endB : {false, true}) {
        if (!m_scene->isEndOnCurrentSheet(*wire, endB))
            continue; // that end is on another sheet
        const QPointF anchor = mapFromScene(m_scene->endAnchor(*wire, endB).point);
        const qreal distance = QLineF(anchor, QPointF(viewPos)).length();
        if (distance <= best) {
            best = distance;
            nearest = endB;
        }
    }
    return nearest;
}

void SchematicView::finishReattach(const QPointF &scenePos)
{
    const QString wireId = m_reattachWire;
    const bool endB = m_reattachEndB;
    cancelWire();
    const DropTarget target = targetAt(scenePos);
    QUndoStack *stack = m_document->undoStack();
    if (target.end) {
        if (auto command = setWireEnd(m_document->model(), wireId, endB, *target.end, target.lead))
            stack->push(command.release());
    } else {
        // Dropped on empty space: the end moves to a new flying lead there.
        stack->beginMacro(tr("Re-attach wire"));
        const FreeEndRef end = addFreeEndAt(FreeEndKind::FlyingLead, scenePos);
        stack->push(setWireEnd(m_document->model(), wireId, endB, end).release());
        stack->endMacro();
    }
    Selection selection;
    selection.wires.insert(wireId);
    m_selection->setSelection(selection);
}

// ---- moving -----------------------------------------------------------------------

std::vector<PlacedItem *> SchematicView::selectedPlacedItems() const
{
    std::vector<PlacedItem *> items;
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        const int type = item->type();
        if (type == ConnectorItemType || type == SpliceItemType || type == FreeEndItemType)
            items.push_back(static_cast<PlacedItem *>(item));
    }
    return items;
}

void SchematicView::finishRouteDrag()
{
    const QString wireId = std::exchange(m_routeWire, {});
    const bool dragged = std::exchange(m_routeDragging, false);
    WireItem *wire = m_scene->wireItem(wireId);
    if (!dragged || !wire || wire->runX() == m_routeStartX)
        return;
    // Kept per sheet: the wire may be shown on several.
    m_document->undoStack()->push(new SetPlacementsCommand(
        m_document->model(), {{wireId, placementAt(wireId, QPointF(wire->runX(), 0))}}, tr("Move wire")));
}

void SchematicView::cancelRouteDrag()
{
    if (m_routeDragging)
        m_scene->updateWire(m_routeWire); // back to the stored route
    m_routeWire.clear();
    m_routeDragging = false;
}

void SchematicView::rememberPressPositions()
{
    m_pressPositions.clear();
    m_notePressPositions.clear();
    for (PlacedItem *item : selectedPlacedItems())
        m_pressPositions[item->placementKey()] = item->pos();
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        if (item->type() == NoteItemType)
            m_notePressPositions[static_cast<NoteItem *>(item)->id()] = item->pos();
    }
    // What lies wholly inside a selected outline moves with it.
    m_followerPositions.clear();
    m_followerNotePositions.clear();
    m_followLeader.clear();
    for (const auto &[id, pos] : std::map(m_notePressPositions)) {
        NoteItem *frame = m_scene->noteItem(id);
        if (!frame || !frame->isFrame())
            continue;
        if (m_followLeader.isEmpty()) {
            m_followLeader = id;
            m_leaderPressPos = pos;
        }
        for (QGraphicsItem *inside : m_scene->items(frame->frameSceneRect(), Qt::ContainsItemBoundingRect)) {
            if (!inside->isVisible() || inside->isSelected() || inside == frame)
                continue;
            const int type = inside->type();
            if (type == ConnectorItemType || type == SpliceItemType || type == FreeEndItemType) {
                const QString key = static_cast<PlacedItem *>(inside)->placementKey();
                m_followerPositions.emplace(key, inside->pos());
                m_pressPositions.emplace(key, inside->pos());
            } else if (type == NoteItemType) {
                const QString note = static_cast<NoteItem *>(inside)->id();
                m_followerNotePositions.emplace(note, inside->pos());
                m_notePressPositions.emplace(note, inside->pos());
            }
        }
    }
}

void SchematicView::moveFollowers()
{
    if (m_followLeader.isEmpty())
        return;
    NoteItem *leader = m_scene->noteItem(m_followLeader);
    if (!leader)
        return;
    const QPointF delta = leader->pos() - m_leaderPressPos;
    for (const auto &[key, pos] : m_followerPositions) {
        if (PlacedItem *item = m_scene->placedItem(key); item && item->pos() != pos + delta)
            item->setPos(pos + delta);
    }
    for (const auto &[id, pos] : m_followerNotePositions) {
        if (NoteItem *item = m_scene->noteItem(id); item && item->pos() != pos + delta)
            item->setPos(pos + delta);
    }
}

SchematicPlacement SchematicView::placementAt(const QString &key, const QPointF &position) const
{
    const Schematic &schematic = m_document->model()->harness().schematic;
    const SchematicPlacement *old = m_document->model()->placement(key);
    SchematicPlacement placement = old ? *old : SchematicPlacement{};
    if (!old)
        placement.sheetId = m_scene->currentSheet(); // a new placement starts on this sheet
    placement.setPositionOn(schematic.resolvedSheetId(placement.sheetId), m_scene->currentSheet(), position);
    return placement;
}

void SchematicView::commitMoves()
{
    std::map<QString, std::optional<SchematicPlacement>> changes;
    for (const auto &[key, before] : m_pressPositions) {
        PlacedItem *item = m_scene->placedItem(key);
        if (!item || item->pos() == before)
            continue;
        changes[key] = placementAt(key, item->pos());
    }
    m_pressPositions.clear();
    HarnessModel *model = m_document->model();
    auto macro = std::make_unique<QUndoCommand>(tr("Move"));
    if (!changes.empty())
        new SetPlacementsCommand(model, changes, {}, macro.get());
    for (const auto &[id, before] : m_notePressPositions) {
        NoteItem *item = m_scene->noteItem(id);
        const Note *note = model->find<Note>(id);
        if (!item || !note || item->pos() == before)
            continue;
        Note updated = *note;
        updated.position = item->pos();
        new UpdateEntityCommand<Note>(model, updated, {}, macro.get());
    }
    m_notePressPositions.clear();
    m_followerPositions.clear();
    m_followerNotePositions.clear();
    m_followLeader.clear();
    if (macro->childCount() > 0)
        m_document->undoStack()->push(macro.release());
}

bool SchematicView::nudgeSelection(const QPointF &delta)
{
    rememberPressPositions();
    if (m_pressPositions.empty() && m_notePressPositions.empty())
        return false;
    for (const auto &[key, pos] : m_pressPositions) // the selection and what its outlines hold
        m_scene->placedItem(key)->setPos(pos + delta);
    for (const auto &[id, pos] : m_notePressPositions)
        m_scene->noteItem(id)->setPos(pos + delta);
    commitMoves();
    return true;
}

void SchematicView::toggleCollapsed(ConnectorItem *item)
{
    setConnectorDisplay(item->id(), !item->isCollapsed(), item->maxVisibleRows());
}

void SchematicView::setConnectorDisplay(const QString &connectorId, bool collapsed, int maxVisibleRows)
{
    ConnectorItem *item = m_scene->connectorItem(connectorId);
    if (!item || (item->isCollapsed() == collapsed && item->maxVisibleRows() == maxVisibleRows))
        return;
    SchematicPlacement placement = placementAt(connectorId, item->pos());
    placement.collapsed = collapsed;
    placement.maxVisibleRows = maxVisibleRows;
    QString text = tr("Change connector display");
    if (collapsed != item->isCollapsed())
        text = collapsed ? tr("Collapse connector") : tr("Expand connector");
    m_document->undoStack()->push(
        new SetPlacementsCommand(m_document->model(), {{connectorId, placement}}, text));
}

// ---- inline editing ---------------------------------------------------------------

void SchematicView::editPinCell(const QString &connectorId, int row, int column)
{
    ConnectorItem *item = m_scene->connectorItem(connectorId);
    if (!item || row < 0 || row >= item->rowCount())
        return;
    if (item->isCollapsed())
        return;
    item->ensureRowVisible(row);
    m_scene->itemMoved(item);
    ensureVisible(item->mapRectToScene(item->rowRect(row)), 40, 40);
    const Pin &pin = item->connector().pins[size_t(row)];
    const QRectF cell = column == 0 ? item->labelCellRect(row) : item->circuitCellRect(row);
    const QString pinId = pin.id;
    editText(item->mapRectToScene(cell), column == 0 ? pin.label : pin.circuitText,
             [this, connectorId, pinId, row, column](const QString &value, Nav nav) {
                 HarnessModel *model = m_document->model();
                 const Connector *current = model->find<Connector>(connectorId);
                 if (!current)
                     return;
                 Connector updated = *current;
                 for (Pin &p : updated.pins) {
                     if (p.id != pinId)
                         continue;
                     QString &field = column == 0 ? p.label : p.circuitText;
                     if (field != value) {
                         field = value;
                         m_document->undoStack()->push(
                             updateConnector(model, updated,
                                             column == 0 ? tr("Edit pin label") : tr("Edit circuit text"))
                                 .release());
                     }
                     break;
                 }
                 int nextRow = row;
                 int nextColumn = column;
                 switch (nav) {
                 case Nav::None:
                     return;
                 case Nav::Down:
                     ++nextRow;
                     break;
                 case Nav::Up:
                     --nextRow;
                     break;
                 case Nav::Next:
                     nextColumn = column == 0 ? 1 : 0;
                     nextRow += column == 0 ? 0 : 1;
                     break;
                 case Nav::Previous:
                     nextColumn = column == 0 ? 1 : 0;
                     nextRow -= column == 0 ? 1 : 0;
                     break;
                 }
                 QTimer::singleShot(0, this, [this, connectorId, nextRow, nextColumn] {
                     editPinCell(connectorId, nextRow, nextColumn);
                 });
             },
             column == 1 ? preferences::circuitSuggestionsFor(m_document->model()->harness()) : QStringList{});
}

void SchematicView::editConnectorTitle(const QString &connectorId)
{
    ConnectorItem *item = m_scene->connectorItem(connectorId);
    if (!item)
        return;
    editText(item->mapRectToScene(item->titleRect()), item->connector().label,
             [this, connectorId](const QString &value, Nav) {
                 HarnessModel *model = m_document->model();
                 const Connector *current = model->find<Connector>(connectorId);
                 if (!current || current->label == value)
                     return;
                 Connector updated = *current;
                 updated.label = value;
                 m_document->undoStack()->push(
                     new UpdateEntityCommand<Connector>(model, updated, tr("Rename connector")));
             });
}

void SchematicView::editPinCount(const QString &connectorId)
{
    ConnectorItem *item = m_scene->connectorItem(connectorId);
    if (!item)
        return;
    editText(item->mapRectToScene(item->countRect()), QString::number(item->rowCount()),
             [this, connectorId](const QString &value, Nav) {
                 bool ok = false;
                 const int count = value.trimmed().toInt(&ok);
                 if (!ok || count < kMinPins || count > kMaxPins) {
                     emit statusMessage(tr("Pin count must be a whole number from %1 to %2.")
                                            .arg(kMinPins)
                                            .arg(kMaxPins));
                     return;
                 }
                 // Defer: a confirmation dialog must not open inside the editor's focus-out.
                 QTimer::singleShot(0, this, [this, connectorId, count] {
                     changePinCount(this, m_document, connectorId, count);
                 });
             });
}

void SchematicView::renameSelection()
{
    const QList<QGraphicsItem *> selected = m_scene->selectedItems();
    if (selected.size() != 1)
        return;
    QGraphicsItem *item = selected.first();
    HarnessModel *model = m_document->model();
    switch (item->type()) {
    case ConnectorItemType:
        editConnectorTitle(static_cast<ConnectorItem *>(item)->id());
        return;
    case SpliceItemType: {
        const QString id = static_cast<SpliceItem *>(item)->id();
        editText(item->mapRectToScene(QRectF(-60, -28, 120, 18)), model->find<Splice>(id)->label,
                 [this, id](const QString &value, Nav) {
                     HarnessModel *m = m_document->model();
                     Splice s = *m->find<Splice>(id);
                     if (s.label == value)
                         return;
                     s.label = value;
                     m_document->undoStack()->push(new UpdateEntityCommand<Splice>(m, s, tr("Rename splice")));
                 });
        return;
    }
    case FreeEndItemType: {
        const QString id = static_cast<FreeEndItem *>(item)->id();
        editText(item->mapRectToScene(QRectF(-60, -30, 120, 18)), model->find<FreeEnd>(id)->label,
                 [this, id](const QString &value, Nav) {
                     HarnessModel *m = m_document->model();
                     FreeEnd f = *m->find<FreeEnd>(id);
                     f.label = value;
                     if (auto command = updateFreeEnd(m, f, tr("Rename free end")))
                         m_document->undoStack()->push(command.release());
                 });
        return;
    }
    case WireItemType: {
        const QString wireId = static_cast<WireItem *>(item)->id();
        const QPointF center = item->boundingRect().center();
        editText(QRectF(center - QPointF(90, 10), QSizeF(180, 20)), model->find<Wire>(wireId)->name,
                 [this, wireId](const QString &value, Nav) {
                     HarnessModel *m = m_document->model();
                     Wire w = *m->find<Wire>(wireId);
                     if (w.name == value)
                         return;
                     w.name = value;
                     m_document->undoStack()->push(new UpdateEntityCommand<Wire>(m, w, tr("Rename wire")));
                 });
        return;
    }
    default:
        return;
    }
}

// ---- actions ------------------------------------------------------------------------

QString SchematicView::uniqueLabel(const QString &prefix, bool splice) const
{
    QSet<QString> used;
    const Harness &h = m_document->model()->harness();
    if (splice) {
        for (const Splice &s : h.splices)
            used.insert(s.label);
    } else {
        for (const Connector &c : h.connectors)
            used.insert(c.label);
    }
    for (int n = 1;; ++n) {
        const QString label = prefix + QString::number(n);
        if (!used.contains(label))
            return label;
    }
}

QPointF SchematicView::viewCenterSnapped() const
{
    return SchematicScene::snapped(mapToScene(viewport()->rect().center()));
}

QPointF SchematicView::unoccupiedPosition(QPointF position) const
{
    // Step diagonally past any connector or splice already sitting exactly here, so a new item
    // added repeatedly at the view center is visibly offset instead of stacked out of sight.
    const Harness &h = m_document->model()->harness();
    QSet<QString> ids;
    for (const Connector &c : h.connectors)
        ids.insert(c.id);
    for (const Splice &s : h.splices)
        ids.insert(s.id);
    for (const FreeEnd &f : h.freeEnds)
        ids.insert(f.id);
    const QString sheet = m_scene->currentSheet();
    auto occupied = [&](const QPointF &p) {
        for (const QString &key : std::as_const(ids)) {
            if (const auto pos = h.schematic.positionOn(key, sheet); pos && (*pos - p).manhattanLength() < 1)
                return true;
        }
        return false;
    };
    const QPointF step(2 * kCanvasGrid, 2 * kCanvasGrid);
    while (occupied(position))
        position += step;
    return position;
}

QString SchematicView::currentSheetModule() const
{
    const QString sheet = m_scene->currentSheet();
    for (const SchematicSheet &s : m_document->model()->harness().schematic.sheets) {
        if (s.id == sheet)
            return s.moduleId;
    }
    return {};
}

void SchematicView::addConnector()
{
    Connector connector;
    connector.id = newId();
    connector.moduleId = currentSheetModule(); // added on a module's sheet: in that module
    connector.label = uniqueLabel(QStringLiteral("J"), false);
    connector.pins = resizedPins({}, 1);
    SchematicPlacement placement;
    placement.position =
        unoccupiedPosition(SchematicScene::snapped(viewCenterSnapped() - QPointF(ConnectorItem::kWidth / 2, 40)));
    placement.sheetId = m_scene->currentSheet();
    const QString id = connector.id;
    m_document->undoStack()->push(new AddEntityCommand<Connector>(
        m_document->model(), std::move(connector), {{id, placement}}, tr("Add connector")));
    Selection selection;
    selection.connectors.insert(id);
    m_selection->setSelection(selection);
}

void SchematicView::addSplice()
{
    Splice splice;
    splice.id = newId();
    splice.moduleId = currentSheetModule(); // added on a module's sheet: in that module
    splice.label = uniqueLabel(QStringLiteral("S"), true);
    SchematicPlacement placement;
    placement.position = unoccupiedPosition(viewCenterSnapped());
    placement.sheetId = m_scene->currentSheet();
    const QString id = splice.id;
    m_document->undoStack()->push(new AddEntityCommand<Splice>(
        m_document->model(), std::move(splice), {{id, placement}}, tr("Add splice")));
    Selection selection;
    selection.splices.insert(id);
    m_selection->setSelection(selection);
}

FreeEndRef SchematicView::addFreeEndAt(FreeEndKind kind, const QPointF &scenePos)
{
    FreeEnd end;
    end.id = newId();
    end.moduleId = currentSheetModule(); // added on a module's sheet: in that module
    end.kind = kind;
    SchematicPlacement placement;
    placement.position = SchematicScene::snapped(scenePos);
    placement.sheetId = m_scene->currentSheet();
    const QString id = end.id;
    m_document->undoStack()->push(new AddEntityCommand<FreeEnd>(m_document->model(), std::move(end),
                                                                {{id, placement}}, tr("Add free end")));
    return FreeEndRef{id};
}

void SchematicView::addFreeEnd(FreeEndKind kind, SchematicSymbol symbol, const QString &label)
{
    FreeEnd end;
    end.id = newId();
    end.moduleId = currentSheetModule(); // added on a module's sheet: in that module
    end.kind = kind;
    end.symbol = symbol;
    end.label = label;
    SchematicPlacement placement;
    placement.position = unoccupiedPosition(viewCenterSnapped());
    placement.sheetId = m_scene->currentSheet();
    const QString id = end.id;
    m_document->undoStack()->push(
        new AddEntityCommand<FreeEnd>(m_document->model(), std::move(end), {{id, placement}},
                                      symbol == SchematicSymbol::Ground ? tr("Add ground")
                                      : kind == FreeEndKind::Eyelet   ? tr("Add eyelet")
                                                                      : tr("Add flying lead")));
    Selection selection;
    selection.freeEnds.insert(id);
    m_selection->setSelection(selection);
}

void SchematicView::addNote()
{
    const QPointF position = viewCenterSnapped();
    editText(QRectF(position, QSizeF(NoteItem::kWidth, 18)), {}, [this, position](const QString &value, Nav) {
        const QString text = value.trimmed();
        if (text.isEmpty())
            return; // nothing typed: no note
        Note note{newId(), NoteCanvas::Schematic, text, position, m_scene->currentSheet(), {}};
        const QString id = note.id;
        m_document->undoStack()->push(
            new AddEntityCommand<Note>(m_document->model(), std::move(note), {}, tr("Add note")));
        Selection selection;
        selection.notes.insert(id);
        m_selection->setSelection(selection);
    });
}

void SchematicView::editNote(const QString &noteId)
{
    NoteItem *item = m_scene->noteItem(noteId);
    if (!item)
        return;
    const QRectF area = item->isFrame()
                            ? QRectF(item->pos() + QPointF(6, 4),
                                     QSizeF(std::clamp(item->note().frameSize->width() - 12, 60.0, 260.0), 18))
                            : QRectF(item->pos(), QSizeF(NoteItem::kWidth, 18));
    editText(area, item->note().text, [this, noteId](const QString &value, Nav) {
        if (auto command = setNoteText(m_document->model(), noteId, value)) // empty text deletes a note
            m_document->undoStack()->push(command.release());
    });
}

void SchematicView::addOutline()
{
    // Around the selected items with a margin (room for the title on top), else a box at
    // the view center.
    QRectF around;
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        const int type = item->type();
        if (type == ConnectorItemType || type == SpliceItemType || type == FreeEndItemType || type == NoteItemType)
            around = around.united(item->sceneBoundingRect());
    }
    QRectF box = around.isNull() ? QRectF(viewCenterSnapped() - QPointF(160, 100), QSizeF(320, 200))
                                 : around.adjusted(-20, -40, 20, 20);
    if (m_scene->snapToGrid()) {
        const QPointF topLeft = SchematicScene::snapped(box.topLeft());
        const QPointF bottomRight = SchematicScene::snapped(box.bottomRight());
        box = QRectF(topLeft, bottomRight);
    }
    box.setSize(box.size().expandedTo(NoteItem::kMinFrameSize));
    Note note{newId(), NoteCanvas::Schematic, {}, box.topLeft(), m_scene->currentSheet(), box.size(), {}};
    const QString id = note.id;
    m_document->undoStack()->push(new AddEntityCommand<Note>(m_document->model(), std::move(note), {}, tr("Add outline")));
    Selection selection;
    selection.notes.insert(id);
    m_selection->setSelection(selection);
    editNote(id); // type its title, e.g. "Steering wheel"
}

void SchematicView::deleteSelection()
{
    // Items and wires also shown on other sheets only leave this one: deleting them would
    // delete them (and the items' wiring) on every sheet.
    Selection s = m_selection->selection();
    const Harness &h = m_document->model()->harness();
    const Schematic &schematic = h.schematic;
    QSet<QString> shared;
    for (QSet<QString> *ids : {&s.connectors, &s.splices, &s.freeEnds}) {
        for (auto it = ids->begin(); it != ids->end();) {
            if (m_scene->isOnCurrentSheet(*it) && schematic.sheetsOf(*it).size() > 1) {
                shared.insert(*it);
                it = ids->erase(it);
            } else {
                ++it;
            }
        }
    }
    QSet<QString> sharedWires;
    for (auto it = s.wires.begin(); it != s.wires.end();) {
        const Wire *wire = m_document->model()->find<Wire>(*it);
        const WireSheets sheets = wire ? wireSheets(h, *wire) : WireSheets{};
        if (sheets.drawnOn(m_scene->currentSheet()) && sheets.sheets.size() > 1) {
            sharedWires.insert(*it);
            it = s.wires.erase(it);
        } else {
            ++it;
        }
    }
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Delete"));
    if (auto command = removeFromSheet(m_document->model(), shared, sharedWires, m_scene->currentSheet())) {
        stack->push(command.release());
        emit statusMessage(tr("Removed from this sheet only: still shown on other sheets."));
    }
    if (!s.connectors.isEmpty() || !s.splices.isEmpty() || !s.freeEnds.isEmpty() || !s.wires.isEmpty()
        || !s.notes.isEmpty() || !s.cables.isEmpty())
        deleteItems(this, m_document, s);
    stack->endMacro();
}

void SchematicView::selectAll()
{
    for (QGraphicsItem *item : m_scene->items()) {
        if (item->flags() & QGraphicsItem::ItemIsSelectable)
            item->setSelected(true);
    }
}

QByteArray SchematicView::selectionFragment() const
{
    const Selection &s = m_selection->selection();
    if (s.connectors.isEmpty() && s.splices.isEmpty() && s.freeEnds.isEmpty())
        return {};
    const Harness &h = m_document->model()->harness();
    Harness fragment = extractFragment(h, s.connectors, s.splices, s.freeEnds);
    // Positions as on this sheet, which is where they were copied from.
    for (auto &[key, placement] : fragment.schematic.placements) {
        if (const auto pos = h.schematic.positionOn(key, m_scene->currentSheet()))
            placement.position = *pos;
        placement.alsoOn.clear();
        placement.sheetId.clear();
    }
    // Mark the selected wires: pasted onto another sheet with the same items, those wires
    // are shown there too (see pasteFragment()).
    for (const Wire &w : fragment.wires) {
        if (s.wires.contains(w.id)) {
            SchematicPlacement marker;
            marker.sheetId = fragment.schematic.sheets.front().id;
            fragment.schematic.placements[Schematic::wireSheetKey(w.id)] = marker;
        }
    }
    return io::writeZip(io::serializeHarness(fragment), nullptr).value_or(QByteArray());
}

void SchematicView::copySelection()
{
    const QByteArray bytes = selectionFragment();
    if (bytes.isEmpty()) {
        emit statusMessage(tr("Select connectors, splices, flying leads or eyelets to copy."));
        return;
    }
    auto *mime = new QMimeData;
    mime->setData(QLatin1StringView(kFragmentMime), bytes);
    QApplication::clipboard()->setMimeData(mime);
    m_pasteCount = 0;
}

void SchematicView::pasteFragmentBytes(const QByteArray &bytes, QPointF offset)
{
    QString error;
    const auto entries = io::readZip(bytes, &error);
    auto fragment = entries ? io::deserializeHarness(*entries, &error) : std::nullopt;
    if (!fragment) {
        emit statusMessage(tr("Could not paste: %1").arg(error));
        return;
    }
    QSet<QString> newIds;
    m_document->undoStack()->push(
        pasteFragment(m_document->model(), std::move(*fragment), offset, &newIds, m_scene->currentSheet())
            .release());
    Selection selection;
    for (const QString &id : newIds) {
        if (m_document->model()->find<Connector>(id))
            selection.connectors.insert(id);
        else if (m_document->model()->find<Splice>(id))
            selection.splices.insert(id);
        else
            selection.freeEnds.insert(id);
    }
    m_selection->setSelection(selection);
}

void SchematicView::paste()
{
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    if (!mime || !mime->hasFormat(QLatin1StringView(kFragmentMime)))
        return;
    ++m_pasteCount;
    pasteFragmentBytes(mime->data(QLatin1StringView(kFragmentMime)), QPointF(40, 40) * m_pasteCount);
}

void SchematicView::duplicateSelection()
{
    const QByteArray bytes = selectionFragment();
    if (!bytes.isEmpty())
        pasteFragmentBytes(bytes, QPointF(40, 40));
}

void SchematicView::align(Qt::Alignment alignment)
{
    const std::vector<PlacedItem *> items = selectedPlacedItems();
    if (items.size() < 2)
        return;
    // Connectors align by their box; point-like items (splices, free ends) by their position.
    auto rectOf = [](PlacedItem *item) {
        if (item->type() == ConnectorItemType)
            return QRectF(item->pos(), static_cast<ConnectorItem *>(item)->bodyRect().size());
        return QRectF(item->pos(), QSizeF(0, 0));
    };
    QRectF bounds;
    for (PlacedItem *item : items)
        bounds = bounds.isNull() ? rectOf(item) : bounds.united(rectOf(item));
    std::map<QString, std::optional<SchematicPlacement>> changes;
    for (PlacedItem *item : items) {
        const QRectF r = rectOf(item);
        QPointF delta;
        if (alignment & Qt::AlignLeft)
            delta.setX(bounds.left() - r.left());
        else if (alignment & Qt::AlignRight)
            delta.setX(bounds.right() - r.right());
        else if (alignment & Qt::AlignHCenter)
            delta.setX(bounds.center().x() - r.center().x());
        if (alignment & Qt::AlignTop)
            delta.setY(bounds.top() - r.top());
        else if (alignment & Qt::AlignBottom)
            delta.setY(bounds.bottom() - r.bottom());
        else if (alignment & Qt::AlignVCenter)
            delta.setY(bounds.center().y() - r.center().y());
        changes[item->placementKey()] = placementAt(item->placementKey(), item->pos() + delta);
    }
    m_document->undoStack()->push(new SetPlacementsCommand(m_document->model(), changes, tr("Align")));
}

void SchematicView::distribute(Qt::Orientation orientation)
{
    std::vector<PlacedItem *> items = selectedPlacedItems();
    if (items.size() < 3)
        return;
    auto coord = [orientation](PlacedItem *item) {
        const QPointF c = item->sceneBoundingRect().center();
        return orientation == Qt::Horizontal ? c.x() : c.y();
    };
    std::sort(items.begin(), items.end(), [&](PlacedItem *a, PlacedItem *b) { return coord(a) < coord(b); });
    const qreal first = coord(items.front());
    const qreal step = (coord(items.back()) - first) / qreal(items.size() - 1);
    std::map<QString, std::optional<SchematicPlacement>> changes;
    for (size_t i = 0; i < items.size(); ++i) {
        const qreal delta = first + step * qreal(i) - coord(items[i]);
        changes[items[i]->placementKey()] = placementAt(
            items[i]->placementKey(),
            items[i]->pos() + (orientation == Qt::Horizontal ? QPointF(delta, 0) : QPointF(0, delta)));
    }
    m_document->undoStack()->push(new SetPlacementsCommand(m_document->model(), changes, tr("Distribute")));
}

void SchematicView::revealSelection()
{
    QRectF bounds;
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        if (item->isVisible())
            bounds |= item->sceneBoundingRect();
    }
    reveal(bounds);
}

int SchematicView::untangleWireRuns()
{
    const Harness &h = m_document->model()->harness();
    auto item = [](const WireEnd &end) {
        if (const auto *pin = std::get_if<PinRef>(&end))
            return pin->connectorId;
        if (const auto *splice = std::get_if<SpliceRef>(&end))
            return splice->spliceId;
        return std::get<FreeEndRef>(end).freeEndId;
    };

    const QSet<QString> chosen = m_selection->selection().wires;
    std::vector<calc::RunWire> wires;
    for (const Wire &w : h.wires) {
        const WireItem *wire = m_scene->wireItem(w.id);
        if (!wire || !wire->isVisible() || wire->isOffSheet())
            continue;
        wires.push_back({w.id, WireItem::turnPoint(wire->anchorA()),
                         WireItem::turnPoint(wire->anchorB()), {item(w.endA), item(w.endB)}, wire->runX(),
                         chosen.isEmpty() || chosen.contains(w.id)});
    }
    std::vector<calc::RunObstacle> obstacles;
    for (QGraphicsItem *it : m_scene->items()) {
        const int type = it->type();
        if (it->isVisible() && (type == ConnectorItemType || type == SpliceItemType || type == FreeEndItemType)) {
            const qreal grow = calc::kItemClearance;
            obstacles.push_back({static_cast<PlacedItem *>(it)->placementKey(),
                                 it->sceneBoundingRect().adjusted(-grow, -grow, grow, grow)});
        }
    }

    std::map<QString, std::optional<SchematicPlacement>> changes;
    Selection left;
    for (const calc::PlacedRun &run : calc::untangleRuns(wires, obstacles)) {
        if (std::abs(run.x - m_scene->wireItem(run.wireId)->runX()) > 0.5)
            changes[run.wireId] = placementAt(run.wireId, QPointF(run.x, 0));
        if (!run.crosses.isEmpty() || run.touches)
            left.wires.insert(run.wireId);
    }
    if (!changes.empty())
        m_document->undoStack()->push(
            new SetPlacementsCommand(m_document->model(), changes, tr("Untangle Wire Runs")));
    if (!left.wires.isEmpty())
        m_selection->setSelection(left);
    const int moved = int(changes.size());
    emit statusMessage(left.wires.isEmpty()
                           ? tr("Moved %n wire run(s). No wire crosses another item or touches another wire.",
                                nullptr, moved)
                           : tr("Moved %n wire run(s). ", nullptr, moved)
                                 + tr("%n selected wire(s) still cross an item or touch another wire: "
                                      "move an item to make room.", nullptr, int(left.wires.size())));
    return moved;
}

int SchematicView::find(const QString &text)
{
    if (text != m_searchText) {
        m_searchText = text;
        m_searchIndex = -1;
        m_scene->setSearchText(text);
    }
    if (text.isEmpty())
        return 0;
    const auto matches = m_scene->searchMatches();
    if (matches.empty()) {
        emit statusMessage(tr("No pins match \"%1\".").arg(text));
        return 0;
    }
    m_searchIndex = (m_searchIndex + 1) % int(matches.size());
    const auto &[connectorId, row] = matches[size_t(m_searchIndex)];
    ConnectorItem *item = m_scene->connectorItem(connectorId);
    if (item->isCollapsed())
        toggleCollapsed(item);
    item->ensureRowVisible(row);
    m_scene->itemMoved(item);
    centerOn(item->mapRectToScene(item->rowRect(row)).center());
    Selection selection;
    selection.connectors.insert(connectorId);
    m_selection->setSelection(selection);
    emit statusMessage(tr("Match %1 of %2: %3 : %4")
                           .arg(m_searchIndex + 1)
                           .arg(matches.size())
                           .arg(item->connector().label, item->connector().pins[size_t(row)].label));
    return int(matches.size());
}

// ---- sheets ------------------------------------------------------------------------

void SchematicView::goToOtherSheet(const QString &wireId)
{
    const Wire *wire = m_document->model()->find<Wire>(wireId);
    if (!wire)
        return;
    const WireSheets sheets = wireSheets(m_document->model()->harness(), *wire);
    if (!sheets.sheets.empty())
        return; // drawn in full: no tag
    const bool aHere = sheets.tagSheetA == m_scene->currentSheet();
    const QString farId = wireEndItemId(aHere ? wire->endB : wire->endA);
    m_scene->setCurrentSheet(aHere ? sheets.tagSheetB : sheets.tagSheetA);
    Selection selection;
    selection.wires.insert(wireId);
    m_selection->setSelection(selection);
    if (PlacedItem *item = m_scene->placedItem(farId))
        centerOn(item);
}

void SchematicView::moveSelectionToSheet(const QString &sheetId)
{
    const Selection &s = m_selection->selection();
    QSet<QString> keys = s.connectors;
    keys.unite(s.splices).unite(s.freeEnds);
    auto command = tbh::app::moveToSheet(m_document->model(), keys, s.notes, m_scene->currentSheet(), sheetId);
    if (!command) {
        emit statusMessage(tr("Select connectors, splices, flying leads, eyelets or notes to move to another sheet."));
        return;
    }
    const Selection moved = s; // hiding the items clears the selection
    m_document->undoStack()->push(command.release());
    // Follow the items to their new sheet.
    m_scene->setCurrentSheet(sheetId);
    m_selection->setSelection(moved);
}

void SchematicView::showSelectionOnSheet(const QString &sheetId)
{
    const Selection &s = m_selection->selection();
    std::map<QString, QPointF> positions;
    for (const QSet<QString> *ids : {&s.connectors, &s.splices, &s.freeEnds}) {
        for (const QString &id : *ids) {
            if (PlacedItem *item = m_scene->placedItem(id))
                positions[id] = item->pos(); // same place as on this sheet
        }
    }
    auto command = showOnSheet(m_document->model(), positions, s.wires, sheetId);
    if (!command) {
        emit statusMessage(tr("Select connectors, splices, flying leads, eyelets or wires that are not on that sheet "
                              "yet (a wire also needs both its ends there)."));
        return;
    }
    const Selection shown = s;
    m_document->undoStack()->push(command.release());
    m_scene->setCurrentSheet(sheetId);
    m_selection->setSelection(shown);
}

void SchematicView::showExistingItem(const QString &id)
{
    const QPointF position = unoccupiedPosition(viewCenterSnapped());
    auto command = showOnSheet(m_document->model(), {{id, position}}, {}, m_scene->currentSheet());
    if (!command)
        return;
    m_document->undoStack()->push(command.release());
    Selection selection;
    if (m_document->model()->find<Connector>(id))
        selection.connectors.insert(id);
    else if (m_document->model()->find<Splice>(id))
        selection.splices.insert(id);
    else
        selection.freeEnds.insert(id);
    m_selection->setSelection(selection);
}

void SchematicView::addExistingItemActions(QMenu *menu)
{
    const Harness &h = m_document->model()->harness();
    const QString sheet = m_scene->currentSheet();
    auto add = [&](const QString &id, const QString &label) {
        if (!h.schematic.isOnSheet(id, sheet))
            menu->addAction(label, this, [this, id] { showExistingItem(id); });
    };
    for (const Connector &c : h.connectors)
        add(c.id, c.label.isEmpty() ? tr("(unnamed connector)") : c.label);
    menu->addSeparator();
    for (const Splice &sp : h.splices)
        add(sp.id, sp.label.isEmpty() ? tr("(unnamed splice)") : sp.label);
    menu->addSeparator();
    for (const FreeEnd &f : h.freeEnds)
        add(f.id, describeFreeEnd(f));
    bool any = false;
    for (QAction *action : menu->actions())
        any = any || !action->isSeparator();
    if (!any) {
        menu->clear();
        menu->addAction(tr("Everything is on this sheet already"))->setEnabled(false);
    }
}

void SchematicView::contextMenuEvent(QContextMenuEvent *event)
{
    QGraphicsItem *item = itemAt(event->pos());
    if (item && !item->isSelected()) {
        m_scene->clearSelection();
        item->setSelected(true);
    }
    const Selection &s = m_selection->selection();
    QMenu menu(this);
    const DropTarget target = targetAt(mapToScene(event->pos()));
    if (target.connector && target.row >= 0 && target.row < target.connector->rowCount()) {
        const Connector &c = target.connector->connector();
        const PinRef pin{c.id, c.pins[size_t(target.row)].id};
        menu.addAction(tr("Connect Pin %1 To...").arg(c.pins[size_t(target.row)].label), this,
                       [this, pin] { connectPinByName(pin); });
        menu.addSeparator();
    }
    const QPointF scenePos = mapToScene(event->pos());
    if (item && item->type() == WireItemType) {
        const QString wireId = static_cast<WireItem *>(item)->id();
        menu.addAction(tr("Cut Wire Here"), this, [this, wireId, scenePos] { askAndCutWire(wireId, scenePos); });
        menu.addSeparator();
    }
    if (s.wires.size() >= 2) {
        menu.addAction(tr("Make Twisted / Shielded Cable"), this, [this] { makeCableFromSelection(); });
        menu.addSeparator();
    }
    if (item && item->type() == CableItemType) {
        const Cable &cable = static_cast<CableItem *>(item)->cable();
        const QString cableId = cable.id;
        if (!cable.shielded())
            menu.addAction(tr("Add Shield Wire"), this, [this, cableId] { addShieldWire(cableId); });
        menu.addAction(tr("Ungroup Cable"), this, [this] { deleteSelection(); });
        menu.addSeparator();
    }
    if (item && item->type() == FreeEndItemType
        && static_cast<FreeEndItem *>(item)->freeEnd().kind == FreeEndKind::Cut) {
        const QString freeEndId = static_cast<FreeEndItem *>(item)->id();
        menu.addAction(tr("Replace Cut with Splice"), this, [this, freeEndId] { replaceWithSplice(freeEndId); });
        menu.addSeparator();
    }
    if (!s.connectors.isEmpty() || !s.splices.isEmpty() || !s.freeEnds.isEmpty() || !s.notes.isEmpty()) {
        addMoveToSheetActions(menu.addMenu(tr("Move to Sheet")));
    }
    if (!s.connectors.isEmpty() || !s.splices.isEmpty() || !s.freeEnds.isEmpty() || !s.wires.isEmpty())
        addShowOnSheetActions(menu.addMenu(tr("Also Show on Sheet")));
    addExistingItemActions(menu.addMenu(tr("Add Existing Item to This Sheet")));
    menu.exec(event->globalPos());
}

bool SchematicView::makeCableFromSelection()
{
    HarnessModel *model = m_document->model();
    const QSet<QString> &selected = m_selection->selection().wires;
    QString cableId;
    auto command = makeCable(model, std::vector<QString>(selected.begin(), selected.end()),
                             nextCableLabel(model->harness()), &cableId);
    if (!command) {
        emit statusMessage(tr("Select two or more wires (not shields) to make a cable."));
        return false;
    }
    m_document->undoStack()->push(command.release());
    Selection s;
    s.cables.insert(cableId);
    m_selection->setSelection(s);
    return true;
}

bool SchematicView::addShieldWire(const QString &cableId)
{
    HarnessModel *model = m_document->model();
    const Cable *cable = model->find<Cable>(cableId);
    if (!cable)
        return false;
    // Loose ends a little beyond the first conductor's ends, along its leads.
    QPointF atA = mapToScene(viewport()->rect().center());
    QPointF atB = atA + QPointF(200, 0);
    if (const WireItem *wire = m_scene->wireItem(cable->wireIds.front()); wire && wire->isVisible() && !wire->isOffSheet()) {
        auto beside = [](const Anchor &a) {
            const int direction = a.direction == 0 ? 1 : a.direction;
            return a.point + QPointF(direction * 60, -ConnectorItem::kRowHeight * 1.5);
        };
        atA = beside(wire->anchorA());
        atB = beside(wire->anchorB());
    }
    const bool snap = m_scene->snapToGrid();
    QString shieldId;
    auto command = tbh::app::addShieldWire(model, cableId, snap ? SchematicScene::snapped(atA) : atA,
                                           snap ? SchematicScene::snapped(atB) : atB, m_scene->currentSheet(), &shieldId);
    if (!command)
        return false;
    m_document->undoStack()->push(command.release());
    Selection s;
    s.wires.insert(shieldId);
    m_selection->setSelection(s);
    emit statusMessage(tr("Drag each end of the shield wire onto a splice, eyelet or pin; a bare end is cut back."));
    return true;
}

void SchematicView::askAndCutWire(const QString &wireId, const QPointF &scenePos)
{
    HarnessModel *model = m_document->model();
    const Wire *wire = model->find<Wire>(wireId);
    if (!wire)
        return;
    const Harness &h = model->harness();
    const calc::WireLength route = calc::wireLength(h, calc::LayoutGraph(h), *wire);
    if (route.status != calc::RouteStatus::Ok || route.baseMm <= 0) {
        cutWireAt(wireId, scenePos, std::nullopt);
        emit statusMessage(tr("Wire cut. It is not routed in the layout: when it is, drag one cut end onto the "
                              "other there, so both sit at the cut."));
        return;
    }
    // Both cut ends go to one point in the loom; ask where, measured from either end
    // (a factory connector by default: what an installer can measure from).
    const Units units = h.info.units;
    auto isFactoryPin = [&](const WireEnd &end) {
        const auto *pin = std::get_if<PinRef>(&end);
        const Connector *c = pin ? model->find<Connector>(pin->connectorId) : nullptr;
        return c && c->factory;
    };
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Cut Wire"));
    auto *form = new QFormLayout(&dialog);
    form->addRow(new QLabel(tr("Where along the loom is the wire cut? Its route is %1 long.")
                                .arg(formatLength(route.baseMm, units)),
                            &dialog));
    auto *distance = new QLineEdit(formatLength(route.baseMm / 2, units, false), &dialog);
    auto *from = new QComboBox(&dialog);
    from->addItem(describeWireEnd(h, wire->endA));
    from->addItem(describeWireEnd(h, wire->endB));
    from->setCurrentIndex(!isFactoryPin(wire->endA) && isFactoryPin(wire->endB) ? 1 : 0);
    form->addRow(tr("&Distance (%1):").arg(unitsSymbol(units)), distance);
    form->addRow(tr("&From:"), from);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    distance->selectAll();
    while (dialog.exec() == QDialog::Accepted) {
        const auto mm = parseLength(distance->text(), units);
        if (mm && cutWireAt(wireId, scenePos, CutPosition{from->currentIndex() == 1, *mm}))
            return;
        QMessageBox::warning(&dialog, tr("Cut Wire"),
                             mm ? tr("The cut must be between the two ends of the wire's route, not on a "
                                     "connector, splice or other end along it.")
                                : tr("\"%1\" is not a length in %2.").arg(distance->text(), unitsSymbol(units)));
    }
}

bool SchematicView::cutWireAt(const QString &wireId, const QPointF &scenePos, std::optional<CutPosition> inLoom)
{
    HarnessModel *model = m_document->model();
    const Wire *wire = model->find<Wire>(wireId);
    if (!wire)
        return false;
    // Where both cut ends go in the loom: inside a segment, or in place of a bend or fork.
    std::optional<calc::RoutePoint> loomPoint;
    if (inLoom) {
        loomPoint = calc::pointAlongRoute(calc::LayoutGraph(model->harness()), *wire, inLoom->fromEndB,
                                          inLoom->distanceMm);
        if (!loomPoint)
            return false;
        if (!loomPoint->atNodeId.isEmpty()) {
            const LayoutNode *point = model->find<LayoutNode>(loomPoint->atNodeId);
            if (!point || point->type != LayoutNodeType::Branch)
                return false;
        }
    }
    // The cut ends sit either side of the point, the one for end A on end A's side.
    constexpr qreal kGap = 40;
    const QPointF at = SchematicScene::snapped(scenePos);
    bool endAOnLeft = true;
    if (const PlacedItem *a = m_scene->placedItem(wireEndItemId(wire->endA)))
        endAOnLeft = a->scenePos().x() <= at.x();
    else if (const PlacedItem *b = m_scene->placedItem(wireEndItemId(wire->endB)))
        endAOnLeft = b->scenePos().x() > at.x();
    const QPointF left = SchematicScene::snapped(at - QPointF(kGap, 0));
    const QPointF right = SchematicScene::snapped(at + QPointF(kGap, 0));
    QString secondId;
    std::pair<QString, QString> cutEnds;
    auto command = cutWire(model, wireId, endAOnLeft ? left : right, endAOnLeft ? right : left,
                           m_scene->currentSheet(), &secondId, &cutEnds);
    if (!command)
        return false;
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(command->text());
    stack->push(command.release());
    if (loomPoint)
        placeCutInLoom(cutEnds.first, cutEnds.second, *loomPoint);
    stack->endMacro();
    Selection selection;
    selection.wires = {wireId, secondId};
    m_selection->setSelection(selection);
    return true;
}

void SchematicView::placeCutInLoom(const QString &cutA, const QString &cutB, const calc::RoutePoint &at)
{
    HarnessModel *model = m_document->model();
    QUndoStack *stack = m_document->undoStack();
    if (!at.atNodeId.isEmpty()) {
        // Exactly on a bend or fork: the cut takes its place.
        LayoutNode point = *model->find<LayoutNode>(at.atNodeId);
        point.type = LayoutNodeType::FlyingLead;
        point.refId = cutA;
        point.sharedRefIds = {cutB};
        stack->push(new UpdateEntityCommand<LayoutNode>(model, point, {}));
        return;
    }
    const LayoutSegment segment = *model->find<LayoutSegment>(at.segmentId);
    const QPointF a = model->find<LayoutNode>(segment.nodeA)->position;
    const QPointF b = model->find<LayoutNode>(segment.nodeB)->position;
    const double fromA = at.fromNodeA ? at.offsetMm / segment.lengthMm : 1 - at.offsetMm / segment.lengthMm;
    // The drawing is not to scale: keep the cut clear of the segment's ends.
    const SegmentSplit split = splitAt(a, b, segment.bend, std::clamp(fromA, 0.2, 0.8));
    LayoutNode node;
    node.id = newId();
    node.type = LayoutNodeType::FlyingLead;
    node.refId = cutA;
    node.sharedRefIds = {cutB};
    node.position = split.point;
    const QString nodeId = node.id;
    stack->push(new AddEntityCommand<LayoutNode>(model, std::move(node), {}, {}));
    QString newSegmentId;
    stack->push(
        splitSegmentAt(model, segment.id, nodeId, split.fraction, split.bendA, split.bendB, &newSegmentId).release());
    if (auto distance = setDistanceAlongRun(model, nodeId, at.fromNodeA ? segment.id : newSegmentId, at.offsetMm))
        stack->push(distance.release());
}

void SchematicView::replaceWithSplice(const QString &freeEndId)
{
    Splice splice;
    splice.id = newId();
    splice.label = uniqueLabel(QStringLiteral("S"), true);
    const QString id = splice.id;
    if (auto command = replaceFreeEndWithSplice(m_document->model(), freeEndId, std::move(splice))) {
        m_document->undoStack()->push(command.release());
        Selection selection;
        selection.splices.insert(id);
        m_selection->setSelection(selection);
    }
}

void SchematicView::connectPinByName(const PinRef &pin)
{
    const Harness &harness = m_document->model()->harness();
    QStringList choices;
    for (const WireEndChoice &choice : wireEndChoices(harness)) {
        if (choice.end != WireEnd(pin))
            choices << choice.text;
    }
    QInputDialog dialog(this);
    dialog.setWindowTitle(tr("Connect Pin"));
    dialog.setLabelText(tr("Wire %1 to (a pin as \"Connector : Pin\", a splice or a flying lead; "
                           "separate several with commas):")
                            .arg(describeWireEnd(harness, pin)));
    dialog.setComboBoxItems(choices);
    dialog.setComboBoxEditable(true);
    dialog.setTextValue(pinConnectionsText(harness, pin));
    if (dialog.exec() != QDialog::Accepted)
        return;
    const PinConnections connections{{pin, dialog.textValue()}};
    QStringList unknown;
    if (!checkPinConnections(this, m_document, connections, &unknown)) {
        if (!unknown.isEmpty())
            QMessageBox::warning(this, tr("Connect Pin"),
                                 tr("Nothing is called %1. The pin was not wired.").arg(unknown.join(tr(", "))));
        return;
    }
    UndoBatch batch(m_document->undoStack(), tr("Connect pin"));
    applyPinConnections(m_document, connections, batch);
}

void SchematicView::addMoveToSheetActions(QMenu *menu)
{
    const Schematic &schematic = m_document->model()->harness().schematic;
    for (int i = 0; i < int(schematic.sheets.size()); ++i) {
        const QString id = schematic.sheets[size_t(i)].id;
        QAction *action = menu->addAction(sheetDisplayName(schematic, i), this, [this, id] { moveSelectionToSheet(id); });
        action->setEnabled(id != m_scene->currentSheet());
    }
    menu->addSeparator();
    menu->addAction(tr("New Sheet"), this, [this] {
        QString id;
        m_document->undoStack()->beginMacro(tr("Move to new sheet"));
        m_document->undoStack()->push(addSheet(m_document->model(), &id).release());
        moveSelectionToSheet(id);
        m_document->undoStack()->endMacro();
    });
}

void SchematicView::addShowOnSheetActions(QMenu *menu)
{
    const Schematic &schematic = m_document->model()->harness().schematic;
    for (int i = 0; i < int(schematic.sheets.size()); ++i) {
        const QString id = schematic.sheets[size_t(i)].id;
        QAction *action = menu->addAction(sheetDisplayName(schematic, i), this, [this, id] { showSelectionOnSheet(id); });
        action->setEnabled(id != m_scene->currentSheet());
    }
    menu->addSeparator();
    menu->addAction(tr("New Sheet"), this, [this] {
        QString id;
        m_document->undoStack()->beginMacro(tr("Show on new sheet"));
        m_document->undoStack()->push(addSheet(m_document->model(), &id).release());
        showSelectionOnSheet(id);
        m_document->undoStack()->endMacro();
    });
}

} // namespace tbh::app
