// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Builders for compound edits that must keep the model consistent. Each returns one
// undo command (a macro with children where needed), ready to push.

#include "calc/Bulkhead.h"
#include "model/LayoutAttach.h"
#include "model/ModuleSheets.h"
#include "commands/EntityCommands.h"
#include "model/HarnessModel.h"

#include <QPointF>
#include <QSet>
#include <QUndoCommand>

#include <memory>
#include <optional>

namespace tbh::app {

// Wires that removeItems() would delete: the given wires plus all wires attached to the
// given connectors, splices and free ends.
std::vector<QString> wiresRemovedWith(const Harness &harness, const QSet<QString> &connectorIds,
                                      const QSet<QString> &spliceIds, const QSet<QString> &freeEndIds,
                                      const QSet<QString> &wireIds);

// Also removes the notes in `noteIds`. Layout nodes of removed items stay, unassigned.
// Removed wires leave their cables (pruneCables); a cable left with fewer than two
// conductors is removed.
std::unique_ptr<QUndoCommand> removeItems(HarnessModel *model, const QSet<QString> &connectorIds,
                                          const QSet<QString> &spliceIds,
                                          const QSet<QString> &freeEndIds,
                                          const QSet<QString> &wireIds,
                                          const QSet<QString> &noteIds = {},
                                          const QSet<QString> &cableIds = {});

// Wires attached to pins of the connector that are absent from `newPins`.
std::vector<QString> wiresLostByPinChange(const Harness &harness, const Connector &connector,
                                          const std::vector<Pin> &newPins);

// Replaces the connector's pins, deleting wires on pins that disappear (and dropping them
// from their cables, as removeItems()).
std::unique_ptr<QUndoCommand> setConnectorPins(HarnessModel *model, const QString &connectorId,
                                               std::vector<Pin> newPins, const QString &text);

// Inserts a fragment (see model/Fragment.h) with fresh ids, shifted by `offset`, onto
// schematic sheet `sheetId` (empty = first sheet). Fragment items that still exist with the
// same label and are not on that sheet are shown there instead of copied (wires touching
// them are not copied); their ids are returned too. Wires between two reused items are
// shown there too when the fragment marks them with a Schematic::wireSheetKey entry (the
// wires selected when copying). New wires are drawn on that sheet and numbered with new
// circuit ids.
// Returns the new connector and splice ids through the out-parameter.
std::unique_ptr<QUndoCommand> pasteFragment(HarnessModel *model, Harness fragment, QPointF offset,
                                            QSet<QString> *newItemIds, const QString &sheetId = {});

// Adds a wire; one without a circuit id gets nextCircuitId(). Empty circuit text is filled across it (fillEmptyCircuitText): a pin
// without text takes the text of the pin at the other end (through splices), and an
// unnamed wire takes it as its name. An end item not in the layout joins its module's loom
// (attachToLoom), flagged until moved or confirmed. One undo step.
std::unique_ptr<QUndoCommand> addWire(HarnessModel *model, Wire wire, Placements placements,
                                      const QString &text);

// Replaces a connector with `updated`. For pins whose circuit text was changed to a
// non-empty value, empty circuit text at the other end of their wires, and through
// splices, is filled (fillEmptyCircuitText). A pin whose text was renamed takes the
// rename along its net: pins and wires there that still had the old text get the new one
// (renameCircuitText). Returns null if nothing changes.
std::unique_ptr<QUndoCommand> updateConnector(HarnessModel *model, const Connector &updated,
                                              const QString &text);

// Mates `connectorId` with `mateId` (empty = unmate): both name each other, and connectors
// they were mated with before are let go. Returns null if nothing changes.
std::unique_ptr<QUndoCommand> setMate(HarnessModel *model, const QString &connectorId, const QString &mateId);

// Puts the connectors, splices and free ends in module `moduleId` (empty = none). One undo
// step; null if nothing changes.
std::unique_ptr<QUndoCommand> setModule(HarnessModel *model, const QSet<QString> &connectorIds,
                                        const QSet<QString> &spliceIds, const QSet<QString> &freeEndIds,
                                        const QString &moduleId);

// Deletes a module; its items stay, in no module.
std::unique_ptr<QUndoCommand> removeModule(HarnessModel *model, const QString &moduleId);

// Where and how a bulkhead goes in (see insertBulkhead).
struct BulkheadPlacement
{
    QString segmentId;
    double distanceFromAMm = -1; // from the segment's node A; < 0 = halfway
    bool receptacleOnNodeASide = true; // the panel-mount (pin) half faces node A
    QString panel;     // body panel it mounts through, e.g. "Firewall"
    QString moduleA;   // module of the connectors on the node A side; empty = none
    QString moduleB;
    QString label;     // base label, e.g. "BH1"; empty = nextBulkheadLabel(); more housings count on
    // Where along the segment's vehicle route (node A and B placed in the Vehicle view) the
    // bulkhead sits, e.g. where the route goes through the panel; unset = the same fraction of
    // the way as distanceFromAMm. The new connector nodes are placed there and the route
    // points split between the two halves.
    std::optional<double> vehicleAlongMm;
};

// "BH1", "BH2"... the first n with no connector labeled "BHn-J" or "BHn-P".
QString nextBulkheadLabel(const Harness &harness, int skip = 0);

// Applies a usable plan (calc::planBulkhead for the wires through the segment) as one undo
// step. Each housing becomes a mated pair: the receptacle "<label>-J" (pins, the panel side,
// named for `panel`) and the plug "<label>-P", with the planned terminals in their cavities,
// a cavity plug in each spare, and the modules of their sides (with several housings, a side
// with no module given gets a new one, so all its halves are one module). Each wire through the segment
// is cut there: it keeps its end A and runs to its cavity on that side; a new wire, with the
// next circuit id and the same name, color, gauge, type and current, runs from the mating
// cavity to its old end B. Manual routes and length overrides of the cut wires are cleared.
// A cable through the segment keeps its node A side halves; a new cable (label + "'") takes
// the node B side halves. The segment ends at the near connector, at `distanceFromAMm`; a new
// segment, with its sleeving and the rest of its length, runs from the far connector to
// node B, and accessories past the cut move onto it. With several housings, branch points
// join them to the two halves of the segment with segments of no length. Null when the plan
// is not usable or the segment does not exist.
std::unique_ptr<QUndoCommand> insertBulkhead(HarnessModel *model, const calc::BulkheadPlan &plan,
                                             const BulkheadPlacement &placement,
                                             QSet<QString> *newConnectorIds = nullptr);

// ---- Layout in step with the schematic (model/LayoutAttach.h) -------------------------

// Joins every wired item that is not in the layout to its module's loom (attachToLoom), as
// one undo step; null if none can be. What was joined goes to `notes`.
std::unique_ptr<QUndoCommand> attachWiredItems(HarnessModel *model, QStringList *notes = nullptr);
// Clears the app's flags on layout points it placed in the layout (autoPlaced) or in the vehicle
// (vehicleEstimated), and on components at an estimated spot: those in `nodeIds` and
// `componentIds`, or all flagged when both are empty. Null if none is flagged.
std::unique_ptr<QUndoCommand> confirmLayoutPoints(HarnessModel *model, const QSet<QString> &nodeIds = {},
                                                  const QSet<QString> &componentIds = {});

// ---- Modules and their sheets (model/ModuleSheets.h) ----------------------------------

// Brings modules and module sheets in step with the bulkheads (syncModulesAndSheets) as one
// undo step: new modules, items' modules, the sheet list and placements. Null if nothing
// changes; what changed and any conflicts go to `result`.
std::unique_ptr<QUndoCommand> syncModuleSheets(HarnessModel *model, ModuleSync *result = nullptr);

// ---- Routing in the vehicle (calc/PanelRouter.h) --------------------------------------

// How far the router holds a segment's bundle center off the panels: half its bundle
// diameter plus 3 mm of clearance, and no less than 6 mm.
double routeStandoffMm(const Harness &harness, const Library &library, const QString &segmentId);

struct AutoRouteReport
{
    int routed = 0;    // segments given a route along the panels
    int unplaced = 0;  // segments skipped: an end not placed in the vehicle
    QStringList problems; // segments the router could not route, and why
};
// Routes segments (`segmentIds`, empty = all) along the body panels between their placed ends,
// through the mounts and route pins on them in route order, and through the panels they are
// marked to go through by a grommet. Their route points are replaced and become the router's
// (LayoutSegment::routeAuto). One undo step; null if nothing changes.
std::unique_ptr<QUndoCommand> autoRouteSegments(HarnessModel *model, const vehicle::Package &package,
                                                const QSet<QString> &segmentIds, AutoRouteReport *report = nullptr);

// Settles again the router's routes (routeAuto) of segments that end at `nodeIds` or are in
// `segmentIds`, after an end, a mount or a pin moved. Null if none changes.
std::unique_ptr<QUndoCommand> resettleAround(HarnessModel *model, const vehicle::Package &package,
                                             const QSet<QString> &nodeIds, const QSet<QString> &segmentIds = {});

struct MountReport
{
    int added = 0;
    QStringList unsupported; // segments with a stretch over the limit and nothing to fix a mount to
};
// Adds mounts on routed segments (`segmentIds`, empty = all) so that no run between supports is
// longer than `maxSpacingMm` (mounts already there count). Each new mount sits on the route,
// against a panel, with its distance along the segment. One undo step; null if none is added.
std::unique_ptr<QUndoCommand> suggestMounts(HarnessModel *model, const vehicle::Package &package,
                                            const QSet<QString> &segmentIds, double maxSpacingMm,
                                            MountReport *report = nullptr);

// Applies several wire updates as one undo step.
std::unique_ptr<QUndoCommand> updateWires(HarnessModel *model, const std::vector<Wire> &wires,
                                          const QString &text);

// Removes layout nodes, segments, notes and accessories. Segments on removed nodes go too,
// and accessories on removed segments; wires whose manual route used a removed segment fall
// back to automatic routing.
std::unique_ptr<QUndoCommand> removeLayoutItems(HarnessModel *model, const QSet<QString> &nodeIds,
                                                const QSet<QString> &segmentIds,
                                                const QSet<QString> &noteIds = {},
                                                const QSet<QString> &accessoryIds = {});

// Sets a note's text (trimmed). Empty text deletes the note, except an outline (frameSize),
// which keeps no title. Returns null if the note is missing or nothing changes.
std::unique_ptr<QUndoCommand> setNoteText(HarnessModel *model, const QString &noteId, const QString &text);

// Joins branch point `branchId` into node `intoId`: its segments are re-attached to
// `intoId`, segments between the two are removed (manual routes through them fall back to
// automatic, their accessories are removed), and the branch point is deleted. Returns null unless `branchId` is a branch
// point and `intoId` another existing node.
std::unique_ptr<QUndoCommand> mergeBranchInto(HarnessModel *model, const QString &branchId,
                                              const QString &intoId);

// Puts node `nodeId`, which has no segments yet, inside segment `segmentId` (e.g. a splice
// in the middle of a sleeved run): the segment keeps its id and now runs nodeA-node, and a
// new segment runs node-nodeB. Both keep the label and sleeving. The entered length is
// split at `fraction` (0..1 from nodeA), and each half gets its drawing bend. Manual routes
// through the segment fall back to automatic. Accessories on it stay where they are along
// the run: those past the split move to the new segment. Returns null unless the segment exists and
// the node exists with no segments; the new segment's id goes to `newSegmentId`.
std::unique_ptr<QUndoCommand> splitSegmentAt(HarnessModel *model, const QString &segmentId,
                                             const QString &nodeId, double fraction,
                                             std::optional<QPointF> bendA,
                                             std::optional<QPointF> bendB,
                                             QString *newSegmentId = nullptr);

// Splice stubs: "splice" below means any loom point (isLoomPoint(): a splice or a cut),
// placed into a loom the same way.
// Where along the loom a splice drawn as a stub lands. `stubId` runs from a splice node
// that has no other segment to a node X. The splice falls `distanceMm` from X, walking the
// loom out of X: where several segments leave a point (X itself, or a fork further on), the
// walk follows the one most of the splice's wires are routed through (none or a tie: no
// position). The walk passes bends, forks and splices already inside, not connectors.
// It lands in `segmentId`, `offsetMm` from its end nearer X (`fromNodeA` says which), or
// exactly on point `atNodeId` (segmentId then empty): a splice point, where it sits side by
// side with the splices there, or a bend or fork, which it takes the place of. Empty when
// the stub does not qualify or the distance is not inside the walkable loom.
struct LoomPosition
{
    QString segmentId;
    bool fromNodeA = true;
    double offsetMm = 0;
    QString atNodeId;
};
std::optional<LoomPosition> loomPositionForStub(const Harness &harness, const QString &stubId,
                                                double distanceMm);
// The splice node whose only segment is `stubId`, or empty (whether or not the loom fits a
// distance).
QString spliceOfStub(const Harness &harness, const QString &stubId);
// The stub splice node `spliceNodeId` is drawn on: its only segment, when the other end of
// that segment is a point on a loom (it has other segments too). Empty otherwise, e.g. for
// a splice at the end of a branch of its own.
QString stubOfSplice(const Harness &harness, const QString &spliceNodeId);

// Moves node `nodeId` along the run through it without changing the run's total length:
// the node must have exactly two segments; `fromSegmentId` (one of them) is set to
// `distanceMm` and the other to the rest. When the run has no length yet only
// `fromSegmentId` is set. Returns null if nothing changes, the node is not on exactly two
// segments, or `distanceMm` is not inside the run.
std::unique_ptr<QUndoCommand> setDistanceAlongRun(HarnessModel *model, const QString &nodeId,
                                                  const QString &fromSegmentId, double distanceMm);

// Moves one end of a wire to `newEnd` (re-attach); any manual route is dropped. The old
// end's item (e.g. a free end) stays, except a cut end left without wires, which is removed.
// Empty circuit text is filled across the wire as in addWire(). `lead` is the splice or free
// end lead it uses; the same end with another lead moves the wire to that lead. Returns null
// if nothing changes or both ends would be the same item.
std::unique_ptr<QUndoCommand> setWireEnd(HarnessModel *model, const QString &wireId, bool endB,
                                         const WireEnd &newEnd, WireLead lead = WireLead::Auto);

// Cuts a wire in two, as when an existing (factory) wire is cut to splice in an add-on: the
// wire keeps end A and now ends on a new cut end at `cutA`; a copy with a new id and the next
// circuit id runs from a second cut end at `cutB` to the old end B. Both cut ends are placed
// on `sheetId`. Routes and length overrides are dropped (each piece is shorter). Returns null
// if there is no such wire. `newWireId`, if given, receives the id of the second piece, and
// `cutEndIds` the ids of the cut ends at `cutA` and `cutB`. The cut ends are not placed in
// the layout (see SchematicView::cutWireAt()). A cut cable conductor keeps both pieces in its
// cables; a cut shield keeps the first piece as the shield.
std::unique_ptr<QUndoCommand> cutWire(HarnessModel *model, const QString &wireId, QPointF cutA,
                                      QPointF cutB, const QString &sheetId, QString *newWireId = nullptr,
                                      std::pair<QString, QString> *cutEndIds = nullptr);

// Replaces a free end (e.g. a cut end) with `splice` where it is: on the schematic, in the
// layout, and at the ends of its wires. Returns null if there is no such free end.
std::unique_ptr<QUndoCommand> replaceFreeEndWithSplice(HarnessModel *model, const QString &freeEndId,
                                                       Splice splice);

// Replaces a free end with `updated`. A kind change also changes the type of its layout
// node (eyelet or flying lead). Returns null if nothing changes.
std::unique_ptr<QUndoCommand> updateFreeEnd(HarnessModel *model, const FreeEnd &updated, const QString &text);

// ---- Cables ----
// Deleting a cable (removeItems' `cableIds`) only ungroups: its wires stay.

// Groups wires into a new cable (twisted, built) labeled `label`, conductors in model order.
// Wires that are a cable's shield are left out. Null if fewer than two conductors remain;
// the new id goes to `newCableId`.
std::unique_ptr<QUndoCommand> makeCable(HarnessModel *model, const std::vector<QString> &wireIds,
                                        const QString &label, QString *newCableId = nullptr);
// "TP" + one more than the highest "TP<n>" cable label, e.g. TP1 for none.
QString nextCableLabel(const Harness &harness);
// Gives a cable without a shield a shield wire running between two new bare ends at `atA`
// and `atB` on schematic sheet `sheetId`, named after the cable, with the next circuit id and
// the first conductor's gauge. Each end is then attached like any wire end (to a pin,
// splice, eyelet...). Null if there is no such cable or it has a shield.
std::unique_ptr<QUndoCommand> addShieldWire(HarnessModel *model, const QString &cableId, QPointF atA,
                                            QPointF atB, const QString &sheetId,
                                            QString *shieldWireId = nullptr);
// Deletes the cable's shield wire, and its bare ends no other wire uses. Null without one.
std::unique_ptr<QUndoCommand> removeShieldWire(HarnessModel *model, const QString &cableId);

// Pins with `count` entries: existing pins are kept, new pins get nextPinLabel() labels.
std::vector<Pin> resizedPins(const std::vector<Pin> &pins, int count);

// ---- Schematic sheets ----
// Placement keys of connectors, splices and free ends, and ids of schematic notes, are
// "sheet items". Each builder keeps every other item on the sheet it is on, even when the
// first sheet changes (items with an empty sheet id are on the first sheet).

// Appends a new, unnamed sheet; its id goes to `newSheetId`.
std::unique_ptr<QUndoCommand> addSheet(HarnessModel *model, QString *newSheetId = nullptr);
// Sets a sheet's name (trimmed; empty = "Sheet N"). Null if the sheet is missing or nothing
// changes.
std::unique_ptr<QUndoCommand> renameSheet(HarnessModel *model, const QString &sheetId, const QString &name);
// Removes a sheet; its items move to the sheet before it (the next one for the first sheet),
// keeping their positions. Null for the last remaining sheet or a missing id.
std::unique_ptr<QUndoCommand> removeSheet(HarnessModel *model, const QString &sheetId);
// Moves a sheet to position `toIndex` (clamped). Null if nothing changes.
std::unique_ptr<QUndoCommand> moveSheet(HarnessModel *model, const QString &sheetId, int toIndex);
// Moves the items (placement keys and schematic note ids) shown on sheet `fromSheetId` to
// sheet `toSheetId`, keeping their positions; items shown on other sheets too stay there.
// Wires drawn on the old sheet follow when both their ends are now on the new one. Null if
// the sheet is missing or nothing changes.
std::unique_ptr<QUndoCommand> moveToSheet(HarnessModel *model, const QSet<QString> &placementKeys,
                                          const QSet<QString> &noteIds, const QString &fromSheetId,
                                          const QString &toSheetId);
// Also shows existing connectors, splices and free ends (placement key -> position) and
// wires on sheet `sheetId`: the same items and wires, not copies. A wire is shown only where
// both its ends are (after this command). Items and wires already there are skipped. Null
// if nothing changes.
std::unique_ptr<QUndoCommand> showOnSheet(HarnessModel *model, const std::map<QString, QPointF> &positions,
                                          const QSet<QString> &wireIds, const QString &sheetId);
// Stops showing items and wires on sheet `sheetId` where they are also shown on another sheet
// (they stay in the harness). Null if none qualifies.
std::unique_ptr<QUndoCommand> removeFromSheet(HarnessModel *model, const QSet<QString> &placementKeys,
                                              const QSet<QString> &wireIds, const QString &sheetId);

} // namespace tbh::app
