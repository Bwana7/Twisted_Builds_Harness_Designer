// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout/LayoutView.h"
#include "vehicle/VehicleView.h"
#include "ui/SideStrip.h"

#include "Document.h"
#include "SelectionModel.h"
#include "calc/WireLength.h"
#include "commands/EditOps.h"
#include "commands/EntityCommands.h"
#include "layout/LayoutScene.h"
#include "model/Queries.h"
#include "ui/Format.h"

#include <QApplication>
#include <QGraphicsLineItem>
#include <QLineF>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QContextMenuEvent>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QSettings>
#include <QHBoxLayout>
#include <QTimer>
#include <QVBoxLayout>

namespace tbh::app {

namespace {
constexpr auto kListCollapsedKey = "layout/unplacedListCollapsed";
}

LayoutView::LayoutView(Document *document, SelectionModel *selection, QWidget *parent)
    : CanvasView(parent)
    , m_document(document)
    , m_selection(selection)
    , m_scene(new LayoutScene(document->model(), selection, this))
{
    setScene(m_scene);
    setAccessibleName(tr("Layout editor"));
    setAccessibleDescription(tr("Branch points and segments of the physical harness. Press ] or [ to move "
                                "between items, arrow keys to move points, Delete to delete."));
    centerOn(0, 0);
    connect(document->model(), &HarnessModel::harnessReset, this, [this] {
        closeEditor();
        cancelSegment();
        m_placeCount = 0;
        fitWhenShown();
    });
}

void LayoutView::setTool(Tool tool)
{
    m_tool = tool;
    cancelSegment();
    viewport()->setCursor(tool == Tool::Segment ? Qt::CrossCursor : Qt::ArrowCursor);
}

void LayoutView::setSnapToGrid(bool on)
{
    m_scene->setSnapToGrid(on);
}

LayoutNodeItem *LayoutView::nodeAt(const QPoint &viewPos) const
{
    for (QGraphicsItem *item : items(viewPos)) {
        if (item->type() == LayoutNodeItemType)
            return static_cast<LayoutNodeItem *>(item);
    }
    return nullptr;
}

LayoutNodeItem *LayoutView::nodeNear(const QPointF &scenePos, const QSet<QString> &exclude,
                                     qreal toleranceGrid, qreal tolerancePixels) const
{
    const qreal tolerance = std::max(toleranceGrid * kCanvasGrid, tolerancePixels / std::max(transform().m11(), 1e-6));
    LayoutNodeItem *best = nullptr;
    qreal bestDistance = tolerance;
    for (const LayoutNode &node : m_document->model()->harness().layoutNodes) {
        if (exclude.contains(node.id))
            continue;
        LayoutNodeItem *item = m_scene->nodeItem(node.id);
        if (!item)
            continue;
        const qreal distance = QLineF(item->pos(), scenePos).length();
        if (distance <= bestDistance) {
            best = item;
            bestDistance = distance;
        }
    }
    return best;
}

LayoutNodeItem *LayoutView::nodeLeadAt(const QPoint &viewPos) const
{
    LayoutNodeItem *node = nodeAt(viewPos);
    return node && node->isStubAt(node->mapFromScene(mapToScene(viewPos))) ? node : nullptr;
}

void LayoutView::setHoveredLead(LayoutNodeItem *node)
{
    const QString id = node ? node->id() : QString();
    if (id == m_hoveredLead)
        return;
    if (LayoutNodeItem *old = m_scene->nodeItem(m_hoveredLead))
        old->setStubHovered(false);
    m_hoveredLead = id;
    if (node)
        node->setStubHovered(true);
    if (m_tool == Tool::Select)
        viewport()->setCursor(node ? Qt::CrossCursor : Qt::ArrowCursor);
}

QPointF LayoutView::nextPlacePosition()
{
    const QPointF center = mapToScene(viewport()->rect().center());
    // Cascade diagonally in runs of 8, starting each run further right, so many items placed
    // at once stay visible.
    const int step = m_placeCount % 8;
    const int run = (m_placeCount / 8) % 6;
    const QPointF offset(30 * step + 120 * run, 30 * step);
    ++m_placeCount;
    return snapToCanvasGrid(center + offset);
}

void LayoutView::addBranchPoint()
{
    LayoutNode node{newId(), LayoutNodeType::Branch, {}, nextPlacePosition(), {}};
    const QString id = node.id;
    m_document->undoStack()->push(
        new AddEntityCommand<LayoutNode>(m_document->model(), std::move(node), {}, tr("Add branch point")));
    Selection s;
    s.layoutNodes.insert(id);
    m_selection->setSelection(s);
}

void LayoutView::placeRefs(const std::vector<LayoutRef> &refs)
{
    if (refs.empty())
        return;
    HarnessModel *model = m_document->model();
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Place in layout"));
    Selection s;
    QSet<QString> placedWithPair;
    for (const LayoutRef &ref : refs) {
        if (placedWithPair.contains(ref.refId))
            continue;
        // Both cut ends of a cut share one point: with the other one if it is placed,
        // else both on a new point.
        const FreeEnd *free = findFreeEnd(model->harness(), ref.refId);
        const FreeEnd *pair = free && free->kind == FreeEndKind::Cut ? findFreeEnd(model->harness(), free->pairedCutId)
                                                                     : nullptr;
        if (pair && pair->kind != FreeEndKind::Cut)
            pair = nullptr;
        if (pair) {
            const auto &nodes = model->harness().layoutNodes;
            const auto holder = std::find_if(nodes.begin(), nodes.end(), [&](const LayoutNode &n) {
                return n.refId == pair->id
                       || std::find(n.sharedRefIds.begin(), n.sharedRefIds.end(), pair->id) != n.sharedRefIds.end();
            });
            if (holder != nodes.end()) {
                LayoutNode joined = *holder;
                joined.sharedRefIds.push_back(ref.refId);
                s.layoutNodes.insert(joined.id);
                stack->push(new UpdateEntityCommand<LayoutNode>(model, joined, tr("Place in layout")));
                continue;
            }
        }
        LayoutNode node{newId(), ref.nodeType, ref.refId, nextPlacePosition(), {}};
        if (pair) {
            node.sharedRefIds = {pair->id};
            placedWithPair.insert(pair->id);
        }
        s.layoutNodes.insert(node.id);
        stack->push(new AddEntityCommand<LayoutNode>(model, std::move(node), {}, tr("Place in layout")));
    }
    stack->endMacro();
    m_selection->setSelection(s);
}

void LayoutView::addNote()
{
    const QPointF position = nextPlacePosition();
    editText(QRectF(position, QSizeF(NoteItem::kWidth, 18)), {}, [this, position](const QString &value, Nav) {
        const QString text = value.trimmed();
        if (text.isEmpty())
            return; // nothing typed: no note
        Note note{newId(), NoteCanvas::Layout, text, position, {}};
        const QString id = note.id;
        m_document->undoStack()->push(
            new AddEntityCommand<Note>(m_document->model(), std::move(note), {}, tr("Add note")));
        Selection s;
        s.notes.insert(id);
        m_selection->setSelection(s);
    });
}

void LayoutView::editNote(const QString &noteId)
{
    NoteItem *item = m_scene->noteItem(noteId);
    if (!item)
        return;
    const QRectF rect(item->pos(), QSizeF(NoteItem::kWidth, 18));
    editText(rect, item->note().text, [this, noteId](const QString &value, Nav) {
        if (auto command = setNoteText(m_document->model(), noteId, value)) // empty text deletes
            m_document->undoStack()->push(command.release());
    });
}

void LayoutView::straightenSegment(const QString &segmentId)
{
    HarnessModel *model = m_document->model();
    const LayoutSegment *current = model->find<LayoutSegment>(segmentId);
    if (!current || !current->bend)
        return;
    LayoutSegment updated = *current;
    updated.bend.reset();
    m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(model, updated, tr("Straighten segment")));
}

void LayoutView::deleteSelection()
{
    const Selection &s = m_selection->selection();
    if (s.layoutNodes.isEmpty() && s.layoutSegments.isEmpty() && s.notes.isEmpty() && s.accessories.isEmpty())
        return;
    m_document->undoStack()->push(
        removeLayoutItems(m_document->model(), s.layoutNodes, s.layoutSegments, s.notes, s.accessories).release());
}

LayoutAccessoryItem *LayoutView::accessoryAt(const QPoint &viewPos) const
{
    for (QGraphicsItem *item : items(viewPos)) {
        if (item->type() == LayoutAccessoryItemType)
            return static_cast<LayoutAccessoryItem *>(item);
    }
    return nullptr;
}

QString LayoutView::addAccessoryAt(const QString &segmentId, const QPointF &scenePos, AccessoryKind kind)
{
    HarnessModel *model = m_document->model();
    const LayoutSegment *segment = model->find<LayoutSegment>(segmentId);
    LayoutSegmentItem *item = m_scene->segmentItem(segmentId);
    if (!segment || !item)
        return {};
    return addAccessory(segmentId,
                        segment->lengthMm > 0 ? std::round(item->parameterNear(scenePos) * segment->lengthMm * 10) / 10
                                              : 0,
                        kind);
}

QString LayoutView::addAccessory(const QString &segmentId, double offsetMm, AccessoryKind kind)
{
    HarnessModel *model = m_document->model();
    if (!model->find<LayoutSegment>(segmentId))
        return {};
    LayoutAccessory accessory;
    accessory.id = newId();
    accessory.kind = kind;
    accessory.segmentId = segmentId;
    accessory.offsetMm = offsetMm;
    // The same label stock or tie as the last one, so a run of them needs no retyping.
    const auto &existing = model->harness().accessories;
    for (auto it = existing.rbegin(); it != existing.rend(); ++it) {
        if (it->kind == kind) {
            accessory.partNumber = it->partNumber;
            break;
        }
    }
    const QString id = accessory.id;
    m_document->undoStack()->push(new AddEntityCommand<LayoutAccessory>(
        model, std::move(accessory), {}, kind == AccessoryKind::Label ? tr("Add label") : tr("Add tie")));
    Selection selection;
    selection.accessories.insert(id);
    m_selection->setSelection(selection);
    if (kind == AccessoryKind::Label)
        editAccessoryText(id);
    return id;
}

QString LayoutView::addTieAtNode(const QString &nodeId)
{
    const Harness &h = m_document->model()->harness();
    const auto usage = calc::wiresBySegment(h, calc::LayoutGraph(h));
    const LayoutSegment *best = nullptr;
    for (const LayoutSegment &s : h.layoutSegments) {
        if ((s.nodeA == nodeId || s.nodeB == nodeId)
            && (!best || usage.value(s.id).size() > usage.value(best->id).size()))
            best = &s;
    }
    if (!best)
        return {};
    return addAccessory(best->id, best->nodeA == nodeId ? 0 : best->lengthMm, AccessoryKind::Tie);
}

void LayoutView::editAccessoryText(const QString &accessoryId)
{
    LayoutAccessoryItem *item = m_scene->accessoryItem(accessoryId);
    const LayoutAccessory *accessory = m_document->model()->find<LayoutAccessory>(accessoryId);
    if (!item || !accessory || accessory->kind != AccessoryKind::Label)
        return;
    QRectF rect = item->mapRectToScene(item->tagRect());
    rect.setWidth(std::max(rect.width(), 120.0));
    editText(rect, accessory->text, [this, accessoryId](const QString &text, Nav) {
        HarnessModel *model = m_document->model();
        const LayoutAccessory *current = model->find<LayoutAccessory>(accessoryId);
        if (!current || current->text == text.trimmed())
            return;
        LayoutAccessory updated = *current;
        updated.text = text.trimmed();
        m_document->undoStack()->push(new UpdateEntityCommand<LayoutAccessory>(model, updated, tr("Edit label text")));
    });
}

void LayoutView::selectAll()
{
    for (QGraphicsItem *item : m_scene->items()) {
        if (item->flags() & QGraphicsItem::ItemIsSelectable)
            item->setSelected(true);
    }
}

void LayoutView::editSegmentLength(const QString &segmentId)
{
    LayoutSegmentItem *item = m_scene->segmentItem(segmentId);
    if (!item)
        return;
    const Units units = m_document->model()->harness().info.units;
    const LayoutSegment &segment = item->segment();
    const QString text = segment.lengthMm > 0 ? formatLength(segment.lengthMm, units, false) : QString();
    editText(QRectF(item->midpoint() - QPointF(46, 17), QSizeF(92, 18)), text,
             [this, segmentId, units](const QString &value, Nav) {
                 HarnessModel *model = m_document->model();
                 const LayoutSegment *current = model->find<LayoutSegment>(segmentId);
                 if (!current)
                     return;
                 if (value.trimmed().isEmpty() && current->lengthMm <= 0)
                     return;
                 const auto mm = parseLength(value, units);
                 if (!mm) {
                     emit statusMessage(tr("\"%1\" is not a length in %2.").arg(value, unitsSymbol(units)));
                     return;
                 }
                 // A length typed on a splice's stub off a loom puts the splice in the loom.
                 if (placeSpliceAlongLoom(segmentId, *mm))
                     return;
                 if (!spliceOfStub(model->harness(), segmentId).isEmpty())
                     emit statusMessage(tr("The splice stays on its own branch: it goes inside a loom only at a "
                                           "distance inside the loom most of its wires run through."));
                 LayoutSegment updated = *current;
                 // Keep the stored value if the shown (rounded) text was not changed.
                 if (value == formatLength(current->lengthMm, units, false))
                     return;
                 updated.lengthMm = *mm;
                 m_document->undoStack()->push(
                     new UpdateEntityCommand<LayoutSegment>(model, updated, tr("Set segment length")));
             });
}

bool LayoutView::placeSpliceAlongLoom(const QString &stubId, double distanceMm)
{
    HarnessModel *model = m_document->model();
    const auto position = loomPositionForStub(model->harness(), stubId, distanceMm);
    const LayoutSegment *stub = model->find<LayoutSegment>(stubId);
    if (!position || !stub)
        return false;
    const QString spliceNodeId = spliceOfStub(model->harness(), stubId);
    if (!position->atNodeId.isEmpty())
        return placeSpliceOnPoint(spliceNodeId, position->atNodeId);
    const LayoutSegment *loom = model->find<LayoutSegment>(position->segmentId);
    LayoutSegmentItem *loomItem = m_scene->segmentItem(position->segmentId);
    if (!loom || !loomItem)
        return false;
    // The drawing is not to scale: keep the splice clear of the loom's ends.
    const double fromA = position->fromNodeA ? position->offsetMm / loom->lengthMm
                                             : 1 - position->offsetMm / loom->lengthMm;
    const SegmentSplit split = splitAt(loomItem->endA(), loomItem->endB(), loom->bend, std::clamp(fromA, 0.2, 0.8));
    const QString loomId = loom->id;
    const bool fromNodeA = position->fromNodeA;
    const double offsetMm = position->offsetMm;
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Place splice in loom"));
    LayoutNode moved = *model->find<LayoutNode>(spliceNodeId);
    moved.position = split.point;
    stack->push(new UpdateEntityCommand<LayoutNode>(model, moved, {}));
    stack->push(removeLayoutItems(model, {}, {stubId}, {}).release());
    QString newSegmentId;
    stack->push(splitSegmentAt(model, loomId, spliceNodeId, split.fraction, split.bendA, split.bendB, &newSegmentId)
                    .release());
    if (auto distance = setDistanceAlongRun(model, spliceNodeId, fromNodeA ? loomId : newSegmentId, offsetMm))
        stack->push(distance.release());
    stack->endMacro();
    return true;
}

bool LayoutView::placeSpliceOnPoint(const QString &spliceNodeId, const QString &pointId,
                                    std::unique_ptr<QUndoCommand> *before)
{
    HarnessModel *model = m_document->model();
    const Harness &h = model->harness();
    const LayoutNode *spliceNode = model->find<LayoutNode>(spliceNodeId);
    const LayoutNode *point = model->find<LayoutNode>(pointId);
    if (!spliceNode || !point || spliceNodeId == pointId || !isLoomPoint(h, *spliceNode))
        return false;
    const bool ontoSplice = isLoomPoint(h, *point);
    if (!ontoSplice && point->type != LayoutNodeType::Branch)
        return false;
    const auto legs = std::count_if(h.layoutSegments.begin(), h.layoutSegments.end(), [&](const LayoutSegment &s) {
        return s.nodeA == spliceNodeId || s.nodeB == spliceNodeId;
    });
    const QString stubId = stubOfSplice(h, spliceNodeId);
    if (legs > 1 || (legs == 1 && stubId.isEmpty()))
        return false;

    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Place splice in loom"));
    if (before && *before)
        stack->push(before->release());
    if (ontoSplice) {
        // Side by side with the splices already at that point: this splice's own point and
        // stub go away, and the point holds its splice too.
        LayoutNode joined = *model->find<LayoutNode>(pointId);
        const LayoutNode leaving = *model->find<LayoutNode>(spliceNodeId);
        joined.sharedRefIds.push_back(leaving.refId);
        joined.sharedRefIds.insert(joined.sharedRefIds.end(), leaving.sharedRefIds.begin(),
                                      leaving.sharedRefIds.end());
        stack->push(removeLayoutItems(model, {spliceNodeId}, {}, {}).release());
        stack->push(new UpdateEntityCommand<LayoutNode>(model, joined, {}));
    } else {
        // In place of the bend or fork: the stub goes (unless it runs to this very point,
        // when joining removes it), the splice moves there and takes the point's segments.
        const LayoutSegment *stub = model->find<LayoutSegment>(stubId);
        if (stub && stub->nodeA != pointId && stub->nodeB != pointId)
            stack->push(removeLayoutItems(model, {}, {stubId}, {}).release());
        LayoutNode moved = *model->find<LayoutNode>(spliceNodeId);
        moved.position = model->find<LayoutNode>(pointId)->position;
        stack->push(new UpdateEntityCommand<LayoutNode>(model, moved, {}));
        if (auto join = mergeBranchInto(model, pointId, spliceNodeId))
            stack->push(join.release());
    }
    stack->endMacro();
    return true;
}

bool LayoutView::joinCutEnds(const QString &cutNodeId, const QString &pointId, std::unique_ptr<QUndoCommand> *before)
{
    HarnessModel *model = m_document->model();
    const Harness &h = model->harness();
    auto holdsCut = [&](const LayoutNode *n) {
        const FreeEnd *free = n ? findFreeEnd(h, n->refId) : nullptr;
        return free && free->kind == FreeEndKind::Cut;
    };
    const LayoutNode *leaving = model->find<LayoutNode>(cutNodeId);
    const LayoutNode *point = model->find<LayoutNode>(pointId);
    if (cutNodeId == pointId || !holdsCut(leaving) || !holdsCut(point)
        || std::any_of(h.layoutSegments.begin(), h.layoutSegments.end(), [&](const LayoutSegment &s) {
               return s.nodeA == cutNodeId || s.nodeB == cutNodeId;
           }))
        return false;
    LayoutNode joined = *point;
    joined.sharedRefIds.push_back(leaving->refId);
    joined.sharedRefIds.insert(joined.sharedRefIds.end(), leaving->sharedRefIds.begin(), leaving->sharedRefIds.end());
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Join cut ends"));
    if (before && *before)
        stack->push(before->release());
    stack->push(removeLayoutItems(model, {cutNodeId}, {}, {}).release());
    stack->push(new UpdateEntityCommand<LayoutNode>(model, joined, {}));
    stack->endMacro();
    return true;
}

LayoutSegmentItem *LayoutView::bendHandleAt(const QPoint &viewPos) const
{
    const QPointF scenePos = mapToScene(viewPos);
    const qreal tolerance = 3.0 / std::max(transform().m11(), 1e-6);
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        if (item->type() == LayoutSegmentItemType) {
            auto *segment = static_cast<LayoutSegmentItem *>(item);
            if (segment->isBendHandleAt(scenePos, tolerance))
                return segment;
        }
    }
    return nullptr;
}

void LayoutView::recordPressPositions()
{
    m_pressPositions.clear();
    m_notePressPositions.clear();
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        if (item->type() == LayoutNodeItemType)
            m_pressPositions[static_cast<LayoutNodeItem *>(item)->id()] = item->pos();
        else if (item->type() == NoteItemType)
            m_notePressPositions[static_cast<NoteItem *>(item)->id()] = item->pos();
    }
}

void LayoutView::mousePressEvent(QMouseEvent *event)
{
    closeEditor();
    if (event->button() == Qt::LeftButton && m_tool == Tool::Select) {
        if (LayoutSegmentItem *segment = bendHandleAt(event->pos())) {
            m_bendSegment = segment->id();
            return;
        }
        if (LayoutAccessoryItem *accessory = accessoryAt(event->pos())) {
            CanvasView::mousePressEvent(event); // selects it
            m_dragAccessory = accessory->id();
            m_accessoryPress = event->pos();
            m_accessoryDrop.reset();
            return;
        }
    }
    if (event->button() == Qt::LeftButton) {
        LayoutNodeItem *node = m_tool == Tool::Segment ? nodeAt(event->pos()) : nodeLeadAt(event->pos());
        if (node) {
            m_segmentStart = node->id();
            m_preview = new QGraphicsLineItem(QLineF(node->pos(), node->pos()));
            m_preview->setPen(QPen(palette().color(QPalette::Highlight), 3, Qt::DashLine));
            m_preview->setZValue(10);
            m_scene->addItem(m_preview);
            return;
        }
    }
    CanvasView::mousePressEvent(event);
    if (event->button() == Qt::LeftButton)
        recordPressPositions();
}

void LayoutView::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragAccessory.isEmpty()) {
        const LayoutAccessory *accessory = m_document->model()->find<LayoutAccessory>(m_dragAccessory);
        LayoutSegmentItem *segment = accessory ? m_scene->segmentItem(accessory->segmentId) : nullptr;
        if (segment && (m_accessoryDrop
                        || (event->pos() - m_accessoryPress).manhattanLength() >= QApplication::startDragDistance())) {
            m_accessoryDrop = segment->parameterNear(mapToScene(event->pos()));
            m_scene->previewAccessory(m_dragAccessory, *m_accessoryDrop);
        }
        return;
    }
    if (!m_bendSegment.isEmpty()) {
        if (const LayoutSegment *current = m_document->model()->find<LayoutSegment>(m_bendSegment)) {
            LayoutSegment preview = *current;
            preview.bend = bendFor(preview, mapToScene(event->pos()));
            m_scene->previewSegment(preview);
        }
        return;
    }
    if (m_preview) {
        QPointF end = mapToScene(event->pos());
        LayoutNodeItem *node = nodeAt(event->pos());
        if (!node)
            node = nodeNear(snapToCanvasGrid(end), {m_segmentStart});
        if (node)
            end = node->pos();
        m_preview->setLine(QLineF(m_preview->line().p1(), end));
        return;
    }
    if (event->buttons() == Qt::NoButton) {
        setHoveredLead(nodeLeadAt(event->pos()));
        if (m_hoveredLead.isEmpty() && m_tool == Tool::Select)
            viewport()->setCursor(bendHandleAt(event->pos()) ? Qt::SizeAllCursor : Qt::ArrowCursor);
    }
    CanvasView::mouseMoveEvent(event);
}

void LayoutView::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_dragAccessory.isEmpty() && event->button() == Qt::LeftButton) {
        const QString id = std::exchange(m_dragAccessory, QString());
        CanvasView::mouseReleaseEvent(event);
        HarnessModel *model = m_document->model();
        const LayoutAccessory *current = model->find<LayoutAccessory>(id);
        const LayoutSegment *segment = current ? model->find<LayoutSegment>(current->segmentId) : nullptr;
        if (!m_accessoryDrop || !segment)
            return;
        LayoutAccessory updated = *current;
        // Along the entered length; a segment without a length has no distance to keep.
        updated.offsetMm = segment->lengthMm > 0 ? std::round(*m_accessoryDrop * segment->lengthMm * 10) / 10 : 0;
        if (updated != *current)
            m_document->undoStack()->push(new UpdateEntityCommand<LayoutAccessory>(
                model, updated, updated.kind == AccessoryKind::Label ? tr("Move label") : tr("Move tie")));
        else
            m_scene->previewAccessory(id, LayoutScene::accessoryParameter(m_document->model()->harness(), *current, *segment));
        return;
    }
    if (!m_bendSegment.isEmpty() && event->button() == Qt::LeftButton) {
        const QString id = std::exchange(m_bendSegment, QString());
        HarnessModel *model = m_document->model();
        if (const LayoutSegment *current = model->find<LayoutSegment>(id)) {
            LayoutSegment updated = *current;
            updated.bend = bendFor(updated, mapToScene(event->pos()));
            if (updated.bend != current->bend)
                m_document->undoStack()->push(new UpdateEntityCommand<LayoutSegment>(
                    model, updated, updated.bend ? tr("Bend segment") : tr("Straighten segment")));
            else
                m_scene->previewSegment(*current);
        }
        return;
    }
    if (m_preview && event->button() == Qt::LeftButton) {
        finishSegment(event->pos());
        return;
    }
    CanvasView::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton)
        commitMoves();
}

void LayoutView::finishSegment(const QPoint &viewPos)
{
    const QString from = m_segmentStart;
    const QPointF scenePos = mapToScene(viewPos);
    const QPointF startPos = m_preview->line().p1();
    cancelSegment();
    HarnessModel *model = m_document->model();
    LayoutNodeItem *target = nodeAt(viewPos);
    if (!target) // dropped next to a point: join it rather than stack a new one on it
        target = nodeNear(snapToCanvasGrid(scenePos), {from});
    if (target && target->id() == from)
        return;
    if (!target && QLineF(startPos, scenePos).length() < 15)
        return; // a click, not a drag

    // Released over a bundle: a splice's lead puts the splice itself inside the bundle;
    // any other lead ends on a new point inside the bundle (a branch off it), not on a
    // point that only lies on top of it.
    const QString onSegment = target ? QString() : segmentAt(scenePos, {from});
    if (!onSegment.isEmpty() && placeSpliceInSegment(from, onSegment, scenePos))
        return;

    QUndoStack *stack = m_document->undoStack();
    auto macro = std::make_unique<QUndoCommand>(tr("Add segment"));
    QString to;
    if (target) {
        to = target->id();
    } else {
        LayoutNode branch{newId(), LayoutNodeType::Branch, {}, snapToCanvasGrid(scenePos), {}};
        to = branch.id;
        new AddEntityCommand<LayoutNode>(model, std::move(branch), {}, {}, macro.get());
    }
    LayoutSegment segment{newId(), from, to, 0.0, {}, {}, SleevingCoverage::Full, std::nullopt, {}};
    const QString segmentId = segment.id;
    new AddEntityCommand<LayoutSegment>(model, std::move(segment), {}, {}, macro.get());
    if (onSegment.isEmpty()) {
        stack->push(macro.release());
    } else {
        // Into the bundle first (the point goes onto its line), then the new segment.
        LayoutSegmentItem *loomItem = m_scene->segmentItem(onSegment);
        const SegmentSplit split = splitNear(loomItem->endA(), loomItem->endB(), loomItem->segment().bend, scenePos);
        stack->beginMacro(tr("Add segment"));
        LayoutNode branch{newId(), LayoutNodeType::Branch, {}, split.point, {}};
        const QString branchId = branch.id;
        stack->push(new AddEntityCommand<LayoutNode>(model, std::move(branch), {}, {}));
        stack->push(splitSegmentAt(model, onSegment, branchId, split.fraction, split.bendA, split.bendB).release());
        LayoutSegment drawn{segmentId, from, branchId, 0.0, {}, {}, SleevingCoverage::Full, std::nullopt, {}};
        stack->push(new AddEntityCommand<LayoutSegment>(model, std::move(drawn), {}, {}));
        stack->endMacro();
        macro.reset();
    }
    Selection s;
    s.layoutSegments.insert(segmentId);
    m_selection->setSelection(s);
    // Lengths are entered, not measured: ask for it right away.
    QTimer::singleShot(0, this, [this, segmentId] { editSegmentLength(segmentId); });
}

std::optional<QPointF> LayoutView::bendFor(const LayoutSegment &segment, const QPointF &scenePos) const
{
    LayoutSegmentItem *item = m_scene->segmentItem(segment.id);
    if (!item)
        return segment.bend;
    return bendThroughMidpoint(item->endA(), item->endB(), scenePos);
}

void LayoutView::cancelBend()
{
    const QString id = std::exchange(m_bendSegment, QString());
    if (const LayoutSegment *current = m_document->model()->find<LayoutSegment>(id))
        m_scene->previewSegment(*current);
}

void LayoutView::cancelSegment()
{
    delete m_preview;
    m_preview = nullptr;
    m_segmentStart.clear();
}

void LayoutView::commitMoves()
{
    HarnessModel *model = m_document->model();
    auto macro = std::make_unique<QUndoCommand>(tr("Move"));
    QSet<QString> moved;
    for (const auto &[id, before] : m_pressPositions) {
        LayoutNodeItem *item = m_scene->nodeItem(id);
        const LayoutNode *node = model->find<LayoutNode>(id);
        if (!item || !node || item->pos() == before)
            continue;
        LayoutNode updated = *node;
        updated.position = item->pos();
        updated.autoPlaced = false; // moved by hand: the app's placement is taken care of
        new UpdateEntityCommand<LayoutNode>(model, updated, {}, macro.get());
        moved.insert(id);
    }
    m_pressPositions.clear();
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
    if (macro->childCount() == 0)
        return;
    // A point dropped onto another joins it: the branch point of the two goes away. A
    // splice dropped onto a point in the loom goes there (placeSpliceOnPoint()).
    std::vector<std::pair<QString, QString>> joins; // branch id, into id
    if (moved.size() == 1) {
        const QString id = *moved.begin();
        if (LayoutNodeItem *other = nodeNear(m_scene->nodeItem(id)->pos(), moved, 0.4, 5)) {
            if (placeSpliceOnPoint(id, other->id(), &macro) || joinCutEnds(id, other->id(), &macro)
                || joinCutEnds(other->id(), id, &macro))
                return;
            if (model->find<LayoutNode>(id)->type == LayoutNodeType::Branch)
                joins.emplace_back(id, other->id());
            else if (other->node().type == LayoutNodeType::Branch)
                joins.emplace_back(other->id(), id);
        }
    }
    QUndoStack *stack = m_document->undoStack();
    if (joins.empty() && moved.size() == 1) {
        // A splice dropped onto a bundle goes inside it.
        const QString id = *moved.begin();
        const QPointF pos = m_scene->nodeItem(id)->pos();
        const QString segmentId = segmentAt(pos, {id, stubOfSplice(model->harness(), id)});
        if (!segmentId.isEmpty() && placeSpliceInSegment(id, segmentId, pos, &macro))
            return;
    }
    if (joins.empty()) {
        stack->push(macro.release());
        return;
    }
    stack->beginMacro(tr("Join points"));
    stack->push(macro.release());
    for (const auto &[branch, into] : joins) {
        if (auto join = mergeBranchInto(model, branch, into))
            stack->push(join.release());
    }
    stack->endMacro();
}

QString LayoutView::segmentAt(const QPointF &scenePos, const QSet<QString> &skip) const
{
    // The bundle's own shape (line plus caption) under the point.
    for (QGraphicsItem *under : m_scene->items(scenePos)) {
        if (under->type() != LayoutSegmentItemType)
            continue;
        const LayoutSegment &segment = static_cast<LayoutSegmentItem *>(under)->segment();
        if (!skip.contains(segment.id) && !skip.contains(segment.nodeA) && !skip.contains(segment.nodeB))
            return segment.id;
    }
    return {};
}

bool LayoutView::placeSpliceInSegment(const QString &spliceNodeId, const QString &segmentId,
                                      const QPointF &scenePos, std::unique_ptr<QUndoCommand> *before)
{
    HarnessModel *model = m_document->model();
    const Harness &h = model->harness();
    const LayoutNode *node = model->find<LayoutNode>(spliceNodeId);
    const LayoutSegment *target = model->find<LayoutSegment>(segmentId);
    LayoutSegmentItem *segmentItem = m_scene->segmentItem(segmentId);
    if (!node || !target || !segmentItem || !isLoomPoint(h, *node)
        || target->nodeA == spliceNodeId || target->nodeB == spliceNodeId)
        return false;
    const QString stubId = stubOfSplice(h, spliceNodeId);
    const bool hasSegments = std::any_of(h.layoutSegments.begin(), h.layoutSegments.end(), [&](const LayoutSegment &s) {
        return s.nodeA == spliceNodeId || s.nodeB == spliceNodeId;
    });
    if (hasSegments && stubId.isEmpty())
        return false; // already inside a run, or a branch of its own

    const SegmentSplit split = splitNear(segmentItem->endA(), segmentItem->endB(), target->bend, scenePos);
    // The stub's length is a distance along the bundle only when the bundle starts where the
    // stub did; otherwise the distance is asked for.
    const LayoutSegment *stub = model->find<LayoutSegment>(stubId);
    const QString far = !stub ? QString() : stub->nodeA == spliceNodeId ? stub->nodeB : stub->nodeA;
    const bool fromNodeA = far == target->nodeA;
    const double stubLengthMm = stub && (fromNodeA || far == target->nodeB) ? stub->lengthMm : 0;
    QUndoStack *stack = m_document->undoStack();
    stack->beginMacro(tr("Place splice in bundle"));
    if (before && *before)
        stack->push(before->release());
    LayoutNode updated = *model->find<LayoutNode>(spliceNodeId);
    updated.position = split.point; // onto the line itself
    stack->push(new UpdateEntityCommand<LayoutNode>(model, updated, {}));
    if (!stubId.isEmpty())
        stack->push(removeLayoutItems(model, {}, {stubId}, {}).release());
    QString newSegmentId;
    stack->push(splitSegmentAt(model, segmentId, spliceNodeId, split.fraction, split.bendA, split.bendB, &newSegmentId)
                    .release());
    bool placed = false;
    if (stubLengthMm > 0) {
        const QString fromId = fromNodeA ? segmentId : newSegmentId;
        if (auto distance = setDistanceAlongRun(model, spliceNodeId, fromId, stubLengthMm))
            stack->push(distance.release());
        placed = model->find<LayoutSegment>(fromId)->lengthMm == stubLengthMm;
    }
    stack->endMacro();
    if (!placed)
        QTimer::singleShot(0, this, [this, spliceNodeId] { editPositionAlongRun(spliceNodeId); });
    return true;
}

void LayoutView::editPositionAlongRun(const QString &nodeId)
{
    HarnessModel *model = m_document->model();
    const LayoutNode *node = model->find<LayoutNode>(nodeId);
    if (!node || !isLoomPoint(model->harness(), *node))
        return;
    std::vector<const LayoutSegment *> run;
    for (const LayoutSegment &s : model->harness().layoutSegments) {
        if (s.nodeA == nodeId || s.nodeB == nodeId)
            run.push_back(&s);
    }
    if (run.size() != 2)
        return;
    // Measure from a connector end when there is one (e.g. "2 in from the ECU").
    const auto farOf = [&](const LayoutSegment *s) {
        return model->find<LayoutNode>(s->nodeA == nodeId ? s->nodeB : s->nodeA);
    };
    if (farOf(run[0])->type != LayoutNodeType::Connector && farOf(run[1])->type == LayoutNodeType::Connector)
        std::swap(run[0], run[1]);
    const LayoutSegment &from = *run[0];
    LayoutSegmentItem *fromItem = m_scene->segmentItem(from.id);
    LayoutNodeItem *farItem = m_scene->nodeItem(from.nodeA == nodeId ? from.nodeB : from.nodeA);
    LayoutNodeItem *spliceItem = m_scene->nodeItem(nodeId);
    if (!fromItem || !farItem || !spliceItem)
        return;
    const QString farLabel = farItem->label().isEmpty() ? tr("the branch point") : farItem->label();
    emit statusMessage(tr("Distance from %1 to %2 (the bundle keeps its total length).")
                           .arg(farLabel, spliceItem->label()));
    const Units units = model->harness().info.units;
    const QString segmentId = from.id;
    const QString text = from.lengthMm > 0 ? formatLength(from.lengthMm, units, false) : QString();
    editText(QRectF(fromItem->midpoint() - QPointF(46, 17), QSizeF(92, 18)), text,
             [this, nodeId, segmentId, units, text](const QString &value, Nav) {
                 if (value.trimmed().isEmpty() || value == text)
                     return;
                 const auto mm = parseLength(value, units);
                 if (!mm) {
                     emit statusMessage(tr("\"%1\" is not a length in %2.").arg(value, unitsSymbol(units)));
                     return;
                 }
                 if (auto command = setDistanceAlongRun(m_document->model(), nodeId, segmentId, *mm))
                     m_document->undoStack()->push(command.release());
                 else
                     emit statusMessage(tr("It must sit inside the bundle: enter a distance shorter than its total length."));
             });
}

bool LayoutView::nudgeSelection(const QPointF &delta)
{
    recordPressPositions();
    if (m_pressPositions.empty() && m_notePressPositions.empty())
        return false;
    for (const auto &[id, pos] : m_pressPositions)
        m_scene->nodeItem(id)->setPos(pos + delta);
    for (const auto &[id, pos] : m_notePressPositions)
        m_scene->noteItem(id)->setPos(pos + delta);
    commitMoves();
    return true;
}

void LayoutView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        for (QGraphicsItem *item : items(event->pos())) {
            if (item->type() == NoteItemType) {
                editNote(static_cast<NoteItem *>(item)->id());
                return;
            }
            if (item->type() == LayoutAccessoryItemType) {
                editAccessoryText(static_cast<LayoutAccessoryItem *>(item)->id());
                return;
            }
            if (item->type() == LayoutSegmentItemType) {
                editSegmentLength(static_cast<LayoutSegmentItem *>(item)->id());
                return;
            }
            if (item->type() == LayoutNodeItemType) {
                const auto *node = static_cast<LayoutNodeItem *>(item);
                if (isLoomPoint(m_document->model()->harness(), node->node()) && node->legCount() == 2) {
                    editPositionAlongRun(node->id());
                    return;
                }
                break;
            }
        }
    }
    CanvasView::mouseDoubleClickEvent(event);
}

void LayoutView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (!m_bendSegment.isEmpty())
            cancelBend();
        else if (m_preview)
            cancelSegment();
        else
            m_scene->clearSelection();
        return;
    }
    CanvasView::keyPressEvent(event);
}

void LayoutView::contextMenuEvent(QContextMenuEvent *event)
{
    for (QGraphicsItem *item : items(event->pos())) {
        QMenu menu(this);
        if (item->type() == NoteItemType) {
            const QString id = static_cast<NoteItem *>(item)->id();
            menu.addAction(tr("Edit Note"), this, [this, id] { editNote(id); });
        } else if (item->type() == LayoutAccessoryItemType) {
            const auto *accessory = static_cast<LayoutAccessoryItem *>(item);
            const QString id = accessory->id();
            if (accessory->accessory().kind == AccessoryKind::Label)
                menu.addAction(tr("Edit Label Text"), this, [this, id] { editAccessoryText(id); });
            menu.addAction(tr("Delete"), this, [this, id] {
                m_document->undoStack()->push(removeLayoutItems(m_document->model(), {}, {}, {}, {id}).release());
            });
        } else if (item->type() == LayoutSegmentItemType) {
            const auto *segment = static_cast<LayoutSegmentItem *>(item);
            const QString id = segment->id();
            const QPointF scenePos = mapToScene(event->pos());
            menu.addAction(tr("Edit Length"), this, [this, id] { editSegmentLength(id); });
            menu.addAction(tr("Add Label Here"), this,
                           [this, id, scenePos] { addAccessoryAt(id, scenePos, AccessoryKind::Label); });
            menu.addAction(tr("Add Zip Tie Here"), this,
                           [this, id, scenePos] { addAccessoryAt(id, scenePos, AccessoryKind::Tie); });
            QAction *straighten = menu.addAction(tr("Straighten Segment"), this, [this, id] { straightenSegment(id); });
            straighten->setEnabled(segment->segment().bend.has_value());
        } else if (item->type() == LayoutNodeItemType) {
            const auto *node = static_cast<LayoutNodeItem *>(item);
            const QString id = node->id();
            const bool alongRun = isLoomPoint(m_document->model()->harness(), node->node()) && node->legCount() == 2;
            if (alongRun)
                menu.addAction(tr("Position Along Bundle..."), this, [this, id] { editPositionAlongRun(id); });
            if (node->legCount() > 0)
                menu.addAction(node->node().type == LayoutNodeType::Branch ? tr("Add Zip Tie at Branch")
                                                                          : tr("Add Zip Tie Here"),
                               this, [this, id] { addTieAtNode(id); });
            if (menu.isEmpty())
                break;
        } else {
            continue;
        }
        menu.exec(event->globalPos());
        return;
    }
    CanvasView::contextMenuEvent(event);
}

void LayoutView::revealSelection()
{
    QRectF bounds;
    for (QGraphicsItem *item : scene()->selectedItems()) {
        if (item->isVisible())
            bounds |= item->sceneBoundingRect();
    }
    reveal(bounds);
}

// ---- LayoutEditor ---------------------------------------------------------------

void LayoutEditor::showVehicle(bool vehicle)
{
    m_viewTabs->setCurrentIndex(vehicle ? 1 : 0);
}

bool LayoutEditor::isVehicleShown() const
{
    return m_viewTabs->currentIndex() == 1;
}

LayoutEditor::LayoutEditor(Document *document, SelectionModel *selection, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_view(new LayoutView(document, selection, this))
    , m_unplaced(new QListWidget(this))
{
    auto *side = new QWidget(this);
    side->setObjectName(QStringLiteral("unplacedPanel"));
    m_side = side;
    auto *collapse = new QToolButton(side);
    collapse->setObjectName(QStringLiteral("unplacedCollapse"));
    collapse->setAutoRaise(true);
    collapse->setArrowType(Qt::LeftArrow);
    collapse->setToolTip(tr("Hide this list (it opens again when something needs placing)"));
    collapse->setAccessibleName(tr("Hide the list of items not in the layout"));
    m_listTitle = new QLabel(side);
    QFont font = m_listTitle->font();
    font.setBold(true);
    m_listTitle->setFont(font);
    const QString howTo = tr("Double-click to place, or select several and press Place. Then draw segments by dragging the short lead "
                             "on the side of a point, and type each branch length. To put a splice inside "
                             "a loom, draw a segment from the connector to the splice and type its "
                             "distance, or drag the splice onto the loom; double-click it to change "
                             "the distance.");
    auto *help = new QToolButton(side);
    help->setObjectName(QStringLiteral("unplacedHelp"));
    help->setAutoRaise(true);
    help->setText(QStringLiteral("?"));
    help->setCheckable(true);
    help->setToolTip(howTo);
    help->setAccessibleName(tr("How to place items"));
    m_hint = new QLabel(howTo, side);
    m_hint->setWordWrap(true);
    m_hint->setEnabled(false);
    m_hint->hide();
    connect(help, &QToolButton::toggled, m_hint, &QWidget::setVisible);
    auto *place = new QPushButton(tr("Place"), side);
    auto *placeAll = new QPushButton(tr("Place All"), side);
    placeAll->setToolTip(tr("Place every item in the list, slightly offset from each other"));
    auto *branch = new QPushButton(tr("Add Branch Point"), side);
    auto *note = new QPushButton(tr("Add Note"), side);
    auto *header = new QHBoxLayout;
    header->setSpacing(2);
    header->addWidget(collapse);
    header->addWidget(m_listTitle, 1);
    header->addWidget(help);
    auto *placeRow = new QHBoxLayout;
    placeRow->addWidget(place);
    placeRow->addWidget(placeAll);
    auto *addRow = new QHBoxLayout;
    addRow->addWidget(branch);
    addRow->addWidget(note);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(4, 2, 4, 4);
    sideLayout->setSpacing(4);
    sideLayout->addLayout(header);
    sideLayout->addWidget(m_unplaced, 1);
    sideLayout->addLayout(placeRow);
    sideLayout->addLayout(addRow);
    sideLayout->addWidget(m_hint);

    // Collapsed, the panel leaves this strip at the canvas edge (outside the splitter, so it
    // keeps its width).
    m_strip = new SideStrip(Qt::LeftEdge, this);
    m_strip->setObjectName(QStringLiteral("unplacedStrip"));
    m_strip->hide();
    connect(m_strip, &QAbstractButton::clicked, this, [this] { setListCollapsed(false); });
    connect(collapse, &QToolButton::clicked, this, [this] { setListCollapsed(true); });

    auto *splitter = new QSplitter(this);
    m_splitter = splitter;
    splitter->addWidget(side);
    splitter->addWidget(m_view);
    splitter->setStretchFactor(1, 1);
    splitter->setCollapsible(0, false);
    splitter->setSizes({220, 900});
    auto *formBoard = new QWidget(this);
    formBoard->setObjectName(QStringLiteral("formBoardPage"));
    auto *layout = new QHBoxLayout(formBoard);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_strip);
    layout->addWidget(splitter, 1);
    // Form board (the flat layout drawn above) and Vehicle (the 3D body) as tabs.
    m_vehicle = new VehicleView(document, selection, this);
    m_stack = new QStackedWidget(this);
    m_stack->addWidget(formBoard);
    m_stack->addWidget(m_vehicle);
    m_viewTabs = new QTabBar(this);
    m_viewTabs->setObjectName(QStringLiteral("layoutViewTabs"));
    m_viewTabs->setDocumentMode(true);
    m_viewTabs->setExpanding(false);
    m_viewTabs->setDrawBase(false);
    m_viewTabs->addTab(tr("Form board"));
    m_viewTabs->addTab(tr("Vehicle"));
    m_viewTabs->setTabToolTip(0, tr("The flat harness layout, as built on the board"));
    m_viewTabs->setTabToolTip(1, tr("The vehicle's factory body in 3D, for where things go"));
    connect(m_viewTabs, &QTabBar::currentChanged, m_stack, &QStackedWidget::setCurrentIndex);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(m_viewTabs);
    outer->addWidget(m_stack, 1);

    m_unplaced->setObjectName(QStringLiteral("layoutUnplaced"));
    m_unplaced->setAccessibleName(tr("Items not in the layout yet"));
    m_unplaced->setSelectionMode(QAbstractItemView::ExtendedSelection);
    connect(m_unplaced, &QListWidget::itemActivated, this,
            [this](QListWidgetItem *item) { placeItems({item}); });
    connect(place, &QPushButton::clicked, this, &LayoutEditor::placeSelected);
    connect(placeAll, &QPushButton::clicked, this, &LayoutEditor::placeAll);
    connect(branch, &QPushButton::clicked, m_view, &LayoutView::addBranchPoint);
    connect(note, &QPushButton::clicked, m_view, &LayoutView::addNote);

    HarnessModel *model = document->model();
    connect(model, &HarnessModel::harnessReset, this, [this] { m_unplacedCount = -1; });
    auto schedule = [this] {
        if (m_refreshPending)
            return;
        m_refreshPending = true;
        QTimer::singleShot(0, this, [this] {
            m_refreshPending = false;
            refreshUnplaced();
        });
    };
    connect(model, &HarnessModel::harnessReset, this, schedule);
    connect(model, &HarnessModel::entityAdded, this, schedule);
    connect(model, &HarnessModel::entityChanged, this, schedule);
    connect(model, &HarnessModel::entityRemoved, this, schedule);
    refreshUnplaced();
}

void LayoutEditor::refreshUnplaced()
{
    const Harness &h = m_document->model()->harness();
    QSet<QString> placed;
    for (const LayoutNode &n : h.layoutNodes) {
        placed.insert(n.refId);
        for (const QString &id : n.sharedRefIds)
            placed.insert(id);
    }
    const QString current = m_unplaced->currentItem() ? m_unplaced->currentItem()->data(Qt::UserRole).toString()
                                                      : QString();
    m_unplaced->clear();
    for (const LayoutRef &ref : layoutRefs(h)) {
        if (placed.contains(ref.refId))
            continue;
        QString kind;
        switch (ref.nodeType) {
        case LayoutNodeType::Connector:
            kind = tr("Connector");
            break;
        case LayoutNodeType::Splice:
            kind = tr("Splice");
            break;
        default:
            kind = tr("Wire end");
            break;
        }
        auto *item = new QListWidgetItem(QStringLiteral("%1: %2").arg(kind, ref.label), m_unplaced);
        item->setData(Qt::UserRole, ref.refId);
        if (ref.refId == current)
            m_unplaced->setCurrentItem(item);
    }
    const int count = m_unplaced->count();
    m_listTitle->setText(tr("Not in the layout yet (%1)").arg(count));
    m_strip->setText(count ? tr("Not in the layout yet (%1)").arg(count) : tr("Not in the layout yet: none"));
    m_strip->setToolTip(count ? tr("Show the %n item(s) not in the layout yet", nullptr, count)
                              : tr("Everything is in the layout. Click to show the list anyway."));
    const int before = std::exchange(m_unplacedCount, count);
    if (before < 0) // a harness was opened: closed if nothing to place, else as last left
        applyListCollapsed(count == 0 || QSettings().value(QLatin1String(kListCollapsedKey), false).toBool());
    else if (before == 0 && count > 0)
        applyListCollapsed(false); // something to place now
    else if (before > 0 && count == 0)
        applyListCollapsed(true); // all placed
}

void LayoutEditor::setListCollapsed(bool collapsed)
{
    QSettings().setValue(QLatin1String(kListCollapsedKey), collapsed);
    applyListCollapsed(collapsed);
}

void LayoutEditor::applyListCollapsed(bool collapsed)
{
    m_listCollapsed = collapsed;
    m_side->setVisible(!collapsed);
    m_strip->setVisible(collapsed);
}

void LayoutEditor::placeSelected()
{
    QList<QListWidgetItem *> items = m_unplaced->selectedItems();
    if (items.isEmpty() && m_unplaced->currentItem())
        items.append(m_unplaced->currentItem());
    placeItems(items);
}

void LayoutEditor::placeAll()
{
    QList<QListWidgetItem *> items;
    for (int i = 0; i < m_unplaced->count(); ++i)
        items.append(m_unplaced->item(i));
    placeItems(items);
}

void LayoutEditor::placeItems(const QList<QListWidgetItem *> &items)
{
    QSet<QString> wanted;
    for (const QListWidgetItem *item : items)
        wanted.insert(item->data(Qt::UserRole).toString());
    std::vector<LayoutRef> refs; // model order, so the cascade follows the list
    for (const LayoutRef &ref : layoutRefs(m_document->model()->harness())) {
        if (wanted.contains(ref.refId))
            refs.push_back(ref);
    }
    m_view->placeRefs(refs);
}

} // namespace tbh::app
