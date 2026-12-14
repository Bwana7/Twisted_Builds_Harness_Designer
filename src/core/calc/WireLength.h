// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Wire routing through the layout graph and wire length (PROJECT_PLAN.md 5.5, 8.1).

#include "model/Harness.h"
#include "vehicle/VehiclePackage.h"

#include <QHash>
#include <QSet>

#include <optional>

namespace tbh::calc {

enum class RouteStatus {
    Ok,
    EndANotInLayout, // no layout node references end A
    EndBNotInLayout,
    NoPath,          // both ends placed, but not connected
    InvalidOverride, // routeSegmentIds is not a connected path between the ends
};

struct Route
{
    RouteStatus status = RouteStatus::NoPath;
    std::vector<QString> segmentIds; // in order from end A
};

// Layout node key of a wire end: connector, splice or free end id.
// Layout nodes reference ends through LayoutNode::refId with the same key.
QString endKey(const Wire &wire, bool endB);

// Allowance category of a wire end.
EndType endType(const Harness &harness, const WireEnd &end);

// Adjacency view of the layout, built once and queried per wire.
class LayoutGraph
{
public:
    explicit LayoutGraph(const Harness &harness);

    // Node referencing the wire end, or empty.
    QString nodeForEnd(const Wire &wire, bool endB) const;
    // Manual override if set (validated), else the shortest path by entered length.
    // Layouts are normally trees, where the path is unique. A twisted or shielded cable is
    // routed as one unit: its first conductor with a good route leads, and the other
    // conductors and the shield (without manual routes of their own) take the path that
    // stays on the lead's run as far as their ends allow, so automatic routing never splits
    // the cable.
    Route route(const Wire &wire) const;
    double segmentLengthMm(const QString &segmentId) const { return m_lengths.value(segmentId); }
    // The two nodes of a segment (empty if there is no such segment).
    std::pair<QString, QString> segmentNodes(const QString &segmentId) const { return m_segmentNodes.value(segmentId); }
    // Node id -> distance from `from` along the loom by entered length, for every node
    // connected to it (`from` itself at 0).
    QHash<QString, double> distancesFrom(const QString &from) const;

private:
    struct Edge
    {
        QString segmentId;
        QString otherNode;
    };
    // `preferred`: segments that cost nothing, so the path keeps to them (a cable's run).
    Route shortestPath(const QString &from, const QString &to, const QSet<QString> *preferred = nullptr) const;
    // The route without following a cable: the manual override or the shortest path.
    Route ownRoute(const Wire &wire) const;
    // Dijkstra on entered lengths from `from`, stopping once `to` (if given) is reached.
    // `previous` maps a node to the node and segment it is reached from. With `preferred`,
    // those segments cost 0 and every other one a hair more than its length.
    QHash<QString, double> search(const QString &from, const QString &to,
                                  QHash<QString, std::pair<QString, QString>> *previous,
                                  const QSet<QString> *preferred = nullptr) const;
    bool isPath(const std::vector<QString> &segmentIds, const QString &from, const QString &to) const;

    QHash<QString, std::vector<Edge>> m_adjacency;
    QHash<QString, std::pair<QString, QString>> m_segmentNodes;
    QHash<QString, double> m_lengths;
    QHash<QString, QString> m_nodeByRef;
    // Twisted or shielded cables: their conductors, then the shield, in order.
    std::vector<std::vector<Wire>> m_cables;
    QHash<QString, size_t> m_cableOfWire; // wire id -> index in m_cables
};

// Rounds up to a multiple of `increment` (no rounding if increment <= 0). Values within
// 1e-9 increments of a multiple count as that multiple, so 100.0 stays 100.
double roundUpToIncrement(double value, double increment);

// Every step of 8.1, kept so the UI can explain the number:
//   base   = sum of route segment lengths
//   ends   = allowance(end A) + allowance(end B)
//   twist  = base * twistTakeUpPercent / 100 for a conductor of a built twisted cable, else 0
//   loop   = (base + ends + twist) * serviceLoopPercent / 100
//   total  = base + ends + twist + loop
//   cut    = roundUp(total, lengthRoundingIncrement), or the override if set
struct WireLength
{
    RouteStatus status = RouteStatus::NoPath;
    std::vector<QString> segmentIds;
    double baseMm = 0;
    double endAllowanceAMm = 0;
    double endAllowanceBMm = 0;
    double twistTakeUpMm = 0;
    double serviceLoopMm = 0;
    double totalMm = 0;
    double cutMm = 0;
    bool overridden = false;

    // True if cutMm is meaningful (routed, or overridden).
    bool isKnown() const { return overridden || status == RouteStatus::Ok; }
};

WireLength wireLength(const Harness &harness, const LayoutGraph &graph, const Wire &wire);

// True if the wire is a conductor of a built, twisted cable (it gets the twist take-up).
bool isTwistedByBuilder(const Harness &harness, const QString &wireId);

// Length of the run a cable's conductors share in the layout: the summed lengths of the
// segments every conductor is routed through. Empty if a conductor is not routed.
std::optional<double> cableRunLengthMm(const LayoutGraph &graph, const Harness &harness, const Cable &cable);

// Why a wire is not routed, e.g. "SENSOR : 2 is not placed in the layout". Empty for Ok.
QString routeStatusReason(const Harness &harness, const Wire &wire, RouteStatus status);

// Segment id -> ids of the routed wires passing through it.
QHash<QString, std::vector<QString>> wiresBySegment(const Harness &harness, const LayoutGraph &graph);

// Length of the run a splice point sits in: the splice node must have exactly two segments;
// the run extends both ways through further two-segment splice nodes and ends at any other
// node (connector, branch, ...). Returns the summed segment lengths, or nullopt if the node is
// not such a splice or a segment in the run has no length.
std::optional<double> spliceRunLengthMm(const Harness &harness, const QString &spliceNodeId);

// A point along a wire's route, `distanceMm` from one end (see pointAlongRoute()): inside
// `segmentId`, `offsetMm` from its end nearer that wire end (`fromNodeA` says which end of
// the segment that is), or exactly on point `atNodeId` (segmentId then empty).
struct RoutePoint
{
    QString segmentId;
    bool fromNodeA = true;
    double offsetMm = 0;
    QString atNodeId;
};
// Where the point `distanceMm` along the wire's route from end A (or end B) lies. Empty
// when the wire is not routed, a segment on the way has no length, or the distance is not
// strictly between the wire's two ends.
std::optional<RoutePoint> pointAlongRoute(const LayoutGraph &graph, const Wire &wire, bool fromEndB,
                                          double distanceMm);

// Parts of the layout that belong only to the existing (factory) harness: segments whose
// routed wires are all factory wires (at least one), segments with no routed wires that run
// between two factory connectors, and points whose segments are all such
// segments (at least one), or a factory connector's point with no segments.
struct FactoryParts
{
    QSet<QString> segmentIds;
    QSet<QString> nodeIds;
};
FactoryParts factoryOnlyParts(const Harness &harness, const QHash<QString, std::vector<QString>> &wiresBySegment);

// The factory connector (Connector::factory) nearest to layout node `nodeId` along the loom,
// by entered length, and how far it is: where an installer measures from to find a cut.
// Empty if no factory connector is placed and connected to it.
struct FactoryDistance
{
    QString connectorId;
    double distanceMm = 0;
};
std::optional<FactoryDistance> nearestFactoryConnector(const Harness &harness, const LayoutGraph &graph,
                                                       const QString &nodeId);

struct Problem
{
    // PartMismatch: itemId is the connector or free end whose part does not suit its wire
    // or housing (see calc/PartFit.h).
    // CableSplit / CableWithoutDiameter: itemId is the cable.
    // CableFanOut: itemId is the cable; its wires run untwisted past a breakout (see below).
    enum class Kind {
        UnroutedWire,
        SegmentWithoutLength,
        SleevingTooSmall,
        DuplicateCircuitId,
        PartMismatch,
        CableSplit,
        CableWithoutDiameter,
        CableFanOut,
        ModuleCrossing, // itemId: the wire, whose ends are in two modules
        UnknownModule,  // itemId: the connector, splice or free end naming a missing module
        MateMismatch,   // itemId: the connector whose mate is missing, one-sided or does not fit
        PanelCrossing,  // itemId: the layout segment routed through a body panel (vehicle view)
        ComponentClash, // itemId: a component that runs into a factory component or another one
        ComponentConnector, // itemId: a component listing a connector that is missing or on another
        SupportSpacing,     // itemId: the layout segment with a run between supports over the limit
        AutoPlaced,         // itemId: a layout point the app put in the loom; move or confirm it
        VehicleEstimate     // itemId: a layout point or component at a first-estimate spot in the vehicle
    };
    // Error: the harness cannot be built as drawn. Warning: it can, but should be looked at.
    // Incomplete: a check is waiting on data (a length, a setting).
    enum class Severity { Error, Warning, Incomplete };
    Kind kind;
    QString itemId; // wire, segment, connector, free end or cable id
    QString message;
    Severity severity = Severity::Warning;
};

// Issues the user should fix: unrouted wires, segments without a length, assigned
// sleeving too small for its bundle (needs the effective library), and circuit ids used by
// more than one wire (one problem per id, on its second wire), and connector parts that do
// not suit their wires or housing (partProblems()), twisted or shielded cables that do not
// run whole (below), and bought cables without a jacket diameter. Each has a severity:
// unrouted wires, duplicate circuit ids and cable splits are errors, missing lengths are
// incomplete, the rest warnings unless stated.
//
// A twisted or shielded cable's conductors must share one unbroken run (the jacket, twist
// and shield) and part only at a breakout at each end, each conductor then taking a single
// segment to its own pin or splice. CableSplit errors: the conductors share no run; one
// leaves the run and rejoins it (named: the conductors off the run most of them share; for a
// pair, both); one breaks out early (past the breakout it crosses more than its own
// segment); or the shield leaves the run. CableFanOut: past a breakout the wires run
// untwisted; incomplete while a breakout segment has no length, an error over
// Settings::maxUntwistedMm, a warning with no limit set.
//
// Modules (see Module): a wire whose ends are in two modules is an error (ModuleCrossing);
// an item naming a module that is not in the list, a warning. Mated connectors (mateId):
// a missing mate, one that does not name this connector back, or a wired pin without a
// mating cavity is an error; the same gender or a different cavity count, a warning.
//
// With the harness's vehicle package: a segment routed through a body panel with no bulkhead
// or grommet there is an error (PanelCrossing, see calc::panelCrossings), and a component
// that runs into a factory component a warning (ComponentClash; components running into each
// other are one without the package too).
std::vector<Problem> findProblems(const Harness &harness, const Library &library,
                                  const vehicle::Package *package = nullptr);

// The fix for a CableSplit problem that manual routes cause: the wires of `cableId` (its
// conductors and shield) whose manual routes to clear, after which LayoutGraph routes the
// cable as one unit. Empty when the cable has no CableSplit problem, has no manual routes,
// or clearing them does not remove the problem (an early breakout is fixed in the layout:
// move the breakout or the splice).
std::vector<QString> cableRouteFix(const Harness &harness, const QString &cableId);

} // namespace tbh::calc
