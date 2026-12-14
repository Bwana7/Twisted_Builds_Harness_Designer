// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/WireLength.h"

#include "calc/Bundle.h"
#include "calc/VehicleRoute.h"
#include "calc/PartFit.h"
#include "calc/VehicleFit.h"
#include "calc/VehicleRoute.h"
#include "model/Queries.h"

#include <QHash>
#include <QCoreApplication>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace tbh::calc {

namespace {
// Translation context for this file (picked up by lupdate).
class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::calc::WireLength)
};
} // namespace

namespace {

} // namespace

QString endKey(const Wire &wire, bool endB)
{
    const WireEnd &end = endB ? wire.endB : wire.endA;
    if (const auto *pin = std::get_if<PinRef>(&end))
        return pin->connectorId;
    if (const auto *splice = std::get_if<SpliceRef>(&end))
        return splice->spliceId;
    return std::get<FreeEndRef>(end).freeEndId;
}

EndType endType(const Harness &harness, const WireEnd &end)
{
    if (std::holds_alternative<PinRef>(end))
        return EndType::Pin;
    if (std::holds_alternative<SpliceRef>(end))
        return EndType::Splice;
    const FreeEnd *free = findFreeEnd(harness, std::get<FreeEndRef>(end).freeEndId);
    if (!free)
        return EndType::FlyingLead;
    switch (free->kind) {
    case FreeEndKind::FlyingLead:
        return EndType::FlyingLead;
    case FreeEndKind::Eyelet:
        return EndType::Eyelet;
    case FreeEndKind::RingTerminal:
        return EndType::RingTerminal;
    case FreeEndKind::Bare:
    case FreeEndKind::Cut: // a cut wire end is stripped like a bare end
        return EndType::Bare;
    }
    Q_UNREACHABLE_RETURN(EndType::Bare);
}

LayoutGraph::LayoutGraph(const Harness &harness)
{
    for (const LayoutNode &n : harness.layoutNodes) {
        m_adjacency[n.id];
        if (!n.refId.isEmpty())
            m_nodeByRef.insert(n.refId, n.id);
        for (const QString &id : n.sharedRefIds)
            m_nodeByRef.insert(id, n.id);
    }
    for (const LayoutSegment &s : harness.layoutSegments) {
        m_adjacency[s.nodeA].push_back({s.id, s.nodeB});
        m_adjacency[s.nodeB].push_back({s.id, s.nodeA});
        m_segmentNodes.insert(s.id, {s.nodeA, s.nodeB});
        m_lengths.insert(s.id, calc::segmentLengthMm(harness, s));
    }
    for (const Cable &c : harness.cables) {
        if (!c.twisted && !c.shielded())
            continue;
        std::vector<Wire> wires;
        std::vector<QString> ids = c.wireIds;
        if (c.shielded())
            ids.push_back(c.shieldWireId);
        for (const QString &id : ids) {
            const auto it = std::find_if(harness.wires.begin(), harness.wires.end(),
                                         [&](const Wire &w) { return w.id == id; });
            if (it != harness.wires.end())
                wires.push_back(*it);
        }
        for (const Wire &w : wires)
            m_cableOfWire.insert(w.id, m_cables.size());
        m_cables.push_back(std::move(wires));
    }
}

QString LayoutGraph::nodeForEnd(const Wire &wire, bool endB) const
{
    return m_nodeByRef.value(endKey(wire, endB));
}

Route LayoutGraph::route(const Wire &wire) const
{
    const QString from = nodeForEnd(wire, false);
    const QString to = nodeForEnd(wire, true);
    if (from.isEmpty())
        return {RouteStatus::EndANotInLayout, {}};
    if (to.isEmpty())
        return {RouteStatus::EndBNotInLayout, {}};
    if (!wire.routeSegmentIds.empty()) {
        if (!isPath(wire.routeSegmentIds, from, to))
            return {RouteStatus::InvalidOverride, {}};
        return {RouteStatus::Ok, wire.routeSegmentIds};
    }
    const auto cable = m_cableOfWire.constFind(wire.id);
    if (cable != m_cableOfWire.cend()) {
        // The first conductor with a good route leads; this wire follows its run.
        for (const Wire &lead : m_cables[*cable]) {
            if (lead.id == wire.id)
                break; // this wire leads
            const Route run = ownRoute(lead);
            if (run.status != RouteStatus::Ok)
                continue;
            if (run.segmentIds.empty())
                break;
            const QSet<QString> preferred(run.segmentIds.begin(), run.segmentIds.end());
            return shortestPath(from, to, &preferred);
        }
    }
    return shortestPath(from, to);
}

Route LayoutGraph::ownRoute(const Wire &wire) const
{
    const QString from = nodeForEnd(wire, false);
    const QString to = nodeForEnd(wire, true);
    if (from.isEmpty())
        return {RouteStatus::EndANotInLayout, {}};
    if (to.isEmpty())
        return {RouteStatus::EndBNotInLayout, {}};
    if (!wire.routeSegmentIds.empty()) {
        if (!isPath(wire.routeSegmentIds, from, to))
            return {RouteStatus::InvalidOverride, {}};
        return {RouteStatus::Ok, wire.routeSegmentIds};
    }
    return shortestPath(from, to);
}

bool LayoutGraph::isPath(const std::vector<QString> &segmentIds, const QString &from, const QString &to) const
{
    QString current = from;
    for (const QString &id : segmentIds) {
        const auto it = m_segmentNodes.constFind(id);
        if (it == m_segmentNodes.cend())
            return false;
        if (it->first == current)
            current = it->second;
        else if (it->second == current)
            current = it->first;
        else
            return false;
    }
    return current == to;
}

QHash<QString, double> LayoutGraph::search(const QString &from, const QString &to,
                                          QHash<QString, std::pair<QString, QString>> *previous,
                                          const QSet<QString> *preferred) const
{
    // Off the preferred run every segment costs a hair more than its length, so with lengths
    // still unknown (0) the path keeps to the run rather than tying with a way round it.
    constexpr double kOffRun = 1e-3; // mm
    QHash<QString, double> distance;
    using Item = std::pair<double, QString>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    distance.insert(from, 0);
    queue.push({0, from});
    while (!queue.empty()) {
        const auto [d, node] = queue.top();
        queue.pop();
        if (d > distance.value(node, std::numeric_limits<double>::infinity()))
            continue;
        if (!to.isEmpty() && node == to)
            break;
        for (const Edge &edge : m_adjacency.value(node)) {
            const double step = !preferred                              ? std::max(0.0, m_lengths.value(edge.segmentId))
                                : preferred->contains(edge.segmentId) ? 0.0
                                                                      : std::max(0.0, m_lengths.value(edge.segmentId)) + kOffRun;
            const double next = d + step;
            if (next < distance.value(edge.otherNode, std::numeric_limits<double>::infinity())) {
                distance.insert(edge.otherNode, next);
                if (previous)
                    previous->insert(edge.otherNode, {node, edge.segmentId});
                queue.push({next, edge.otherNode});
            }
        }
    }
    return distance;
}

QHash<QString, double> LayoutGraph::distancesFrom(const QString &from) const
{
    return search(from, {}, nullptr);
}

Route LayoutGraph::shortestPath(const QString &from, const QString &to, const QSet<QString> *preferred) const
{
    if (from == to)
        return {RouteStatus::Ok, {}};
    QHash<QString, std::pair<QString, QString>> previous; // node -> (prev node, segment)
    search(from, to, &previous, preferred);
    if (!previous.contains(to))
        return {RouteStatus::NoPath, {}};
    std::vector<QString> segments;
    for (QString node = to; node != from;) {
        const auto &[prev, segment] = previous[node];
        segments.insert(segments.begin(), segment);
        node = prev;
    }
    return {RouteStatus::Ok, segments};
}

std::optional<RoutePoint> pointAlongRoute(const LayoutGraph &graph, const Wire &wire, bool fromEndB,
                                          double distanceMm)
{
    Route route = graph.route(wire);
    if (route.status != RouteStatus::Ok || distanceMm <= 0)
        return std::nullopt;
    if (fromEndB)
        std::reverse(route.segmentIds.begin(), route.segmentIds.end());
    constexpr double kSame = 1e-6; // mm
    QString at = graph.nodeForEnd(wire, fromEndB);
    double rest = distanceMm;
    for (size_t i = 0; i < route.segmentIds.size(); ++i) {
        const QString &id = route.segmentIds[i];
        const double length = graph.segmentLengthMm(id);
        if (length <= 0)
            return std::nullopt;
        const auto [nodeA, nodeB] = graph.segmentNodes(id);
        const QString next = nodeA == at ? nodeB : nodeA;
        if (rest < length - kSame)
            return RoutePoint{id, nodeA == at, rest, {}};
        if (rest <= length + kSame) // on the point at the end of this segment
            return i + 1 < route.segmentIds.size() ? std::optional(RoutePoint{{}, true, 0, next}) : std::nullopt;
        rest -= length;
        at = next;
    }
    return std::nullopt;
}

FactoryParts factoryOnlyParts(const Harness &harness, const QHash<QString, std::vector<QString>> &wiresBySegment)
{
    QSet<QString> factoryWires;
    for (const Wire &w : harness.wires) {
        if (w.factory)
            factoryWires.insert(w.id);
    }
    QSet<QString> factoryConnectorNodes;
    for (const LayoutNode &n : harness.layoutNodes) {
        if (n.type != LayoutNodeType::Connector)
            continue;
        const auto c = std::find_if(harness.connectors.begin(), harness.connectors.end(),
                                    [&](const Connector &c) { return c.id == n.refId; });
        if (c != harness.connectors.end() && c->factory)
            factoryConnectorNodes.insert(n.id);
    }
    FactoryParts parts;
    for (const LayoutSegment &s : harness.layoutSegments) {
        const std::vector<QString> wires = wiresBySegment.value(s.id);
        // No wires routed yet: factory when it runs between two factory connectors.
        const bool factory = wires.empty()
                                 ? factoryConnectorNodes.contains(s.nodeA) && factoryConnectorNodes.contains(s.nodeB)
                                 : std::all_of(wires.begin(), wires.end(),
                                               [&](const QString &id) { return factoryWires.contains(id); });
        if (factory)
            parts.segmentIds.insert(s.id);
    }
    QHash<QString, bool> allFactory; // node -> all its segments are factory-only so far
    for (const LayoutSegment &s : harness.layoutSegments) {
        const bool factory = parts.segmentIds.contains(s.id);
        for (const QString &node : {s.nodeA, s.nodeB})
            allFactory[node] = allFactory.value(node, true) && factory;
    }
    for (const LayoutNode &n : harness.layoutNodes) {
        if (allFactory.contains(n.id)) {
            if (allFactory.value(n.id))
                parts.nodeIds.insert(n.id);
        } else if (factoryConnectorNodes.contains(n.id)) {
            parts.nodeIds.insert(n.id);
        }
    }
    return parts;
}

std::optional<FactoryDistance> nearestFactoryConnector(const Harness &harness, const LayoutGraph &graph,
                                                       const QString &nodeId)
{
    const QHash<QString, double> distances = graph.distancesFrom(nodeId);
    std::optional<FactoryDistance> nearest;
    for (const LayoutNode &n : harness.layoutNodes) {
        if (n.type != LayoutNodeType::Connector || n.id == nodeId || !distances.contains(n.id))
            continue;
        const auto c = std::find_if(harness.connectors.begin(), harness.connectors.end(),
                                    [&](const Connector &c) { return c.id == n.refId; });
        if (c == harness.connectors.end() || !c->factory)
            continue;
        const double d = distances.value(n.id);
        if (!nearest || d < nearest->distanceMm)
            nearest = FactoryDistance{c->id, d};
    }
    return nearest;
}

double roundUpToIncrement(double value, double increment)
{
    if (increment <= 0)
        return value;
    return std::ceil(value / increment - 1e-9) * increment;
}

WireLength wireLength(const Harness &harness, const LayoutGraph &graph, const Wire &wire)
{
    WireLength result;
    const Route route = graph.route(wire);
    result.status = route.status;
    result.segmentIds = route.segmentIds;
    if (route.status == RouteStatus::Ok) {
        const Settings &s = harness.settings;
        auto allowance = [&](const WireEnd &end) {
            const auto it = s.stripAllowanceMm.find(endType(harness, end));
            return it == s.stripAllowanceMm.end() ? 0.0 : it->second;
        };
        for (const QString &id : route.segmentIds)
            result.baseMm += graph.segmentLengthMm(id);
        result.endAllowanceAMm = allowance(wire.endA);
        result.endAllowanceBMm = allowance(wire.endB);
        if (isTwistedByBuilder(harness, wire.id))
            result.twistTakeUpMm = result.baseMm * s.twistTakeUpPercent / 100.0;
        const double beforeLoop =
            result.baseMm + result.endAllowanceAMm + result.endAllowanceBMm + result.twistTakeUpMm;
        result.serviceLoopMm = beforeLoop * s.serviceLoopPercent / 100.0;
        result.totalMm = beforeLoop + result.serviceLoopMm;
        result.cutMm = roundUpToIncrement(result.totalMm, s.lengthRoundingIncrementMm);
    }
    if (wire.lengthOverrideMm) {
        result.overridden = true;
        result.cutMm = *wire.lengthOverrideMm;
    }
    return result;
}

bool isTwistedByBuilder(const Harness &harness, const QString &wireId)
{
    return std::any_of(harness.cables.begin(), harness.cables.end(), [&](const Cable &c) {
        return c.twisted && c.source == CableSource::Built
               && std::find(c.wireIds.begin(), c.wireIds.end(), wireId) != c.wireIds.end();
    });
}

namespace {

// Routes of a cable's conductors, or empty if one is missing or not routed.
std::vector<Route> conductorRoutes(const LayoutGraph &graph, const Harness &harness, const Cable &cable)
{
    std::vector<Route> routes;
    for (const QString &id : cable.wireIds) {
        const auto it = std::find_if(harness.wires.begin(), harness.wires.end(), [&](const Wire &w) { return w.id == id; });
        if (it == harness.wires.end())
            return {};
        Route route = graph.route(*it);
        if (route.status != RouteStatus::Ok)
            return {};
        routes.push_back(std::move(route));
    }
    return routes;
}

} // namespace

std::optional<double> cableRunLengthMm(const LayoutGraph &graph, const Harness &harness, const Cable &cable)
{
    const std::vector<Route> routes = conductorRoutes(graph, harness, cable);
    if (routes.empty())
        return std::nullopt;
    double length = 0;
    for (const QString &segment : routes.front().segmentIds) {
        const bool shared = std::all_of(routes.begin() + 1, routes.end(), [&](const Route &r) {
            return std::find(r.segmentIds.begin(), r.segmentIds.end(), segment) != r.segmentIds.end();
        });
        if (shared)
            length += graph.segmentLengthMm(segment);
    }
    return length;
}

QHash<QString, std::vector<QString>> wiresBySegment(const Harness &harness, const LayoutGraph &graph)
{
    QHash<QString, std::vector<QString>> result;
    for (const Wire &w : harness.wires) {
        const Route route = graph.route(w);
        if (route.status != RouteStatus::Ok)
            continue;
        for (const QString &segment : route.segmentIds)
            result[segment].push_back(w.id);
    }
    return result;
}

std::optional<double> spliceRunLengthMm(const Harness &harness, const QString &spliceNodeId)
{
    QHash<QString, std::vector<const LayoutSegment *>> segmentsAt;
    for (const LayoutSegment &s : harness.layoutSegments) {
        segmentsAt[s.nodeA].push_back(&s);
        segmentsAt[s.nodeB].push_back(&s);
    }
    QHash<QString, const LayoutNode *> nodes;
    for (const LayoutNode &n : harness.layoutNodes)
        nodes.insert(n.id, &n);
    const auto isPassThroughSplice = [&](const QString &id) {
        const LayoutNode *n = nodes.value(id);
        return n && n->type == LayoutNodeType::Splice && segmentsAt.value(id).size() == 2;
    };
    if (!isPassThroughSplice(spliceNodeId))
        return std::nullopt;

    double total = 0;
    QSet<const LayoutSegment *> visited; // a loop of splices would otherwise never end
    for (const LayoutSegment *start : segmentsAt.value(spliceNodeId)) {
        const LayoutSegment *s = start;
        QString from = spliceNodeId;
        while (s && !visited.contains(s)) {
            visited.insert(s);
            if (s->lengthMm <= 0)
                return std::nullopt;
            total += s->lengthMm;
            const QString next = s->nodeA == from ? s->nodeB : s->nodeA;
            if (!isPassThroughSplice(next))
                break;
            const auto &pair = segmentsAt.value(next);
            s = pair[0] == s ? pair[1] : pair[0];
            from = next;
        }
    }
    return total;
}

QString routeStatusReason(const Harness &harness, const Wire &wire, RouteStatus status)
{
    switch (status) {
    case RouteStatus::Ok:
        return {};
    case RouteStatus::EndANotInLayout:
        return Tr::tr("%1 is not placed in the layout").arg(describeWireEnd(harness, wire.endA));
    case RouteStatus::EndBNotInLayout:
        return Tr::tr("%1 is not placed in the layout").arg(describeWireEnd(harness, wire.endB));
    case RouteStatus::NoPath:
        return Tr::tr("no layout path connects its ends");
    case RouteStatus::InvalidOverride:
        return Tr::tr("its manual route is not a connected path between its ends");
    }
    return {};
}

namespace {

// The checks for one twisted or shielded cable (findProblems() documents them).
void addCableRunProblems(const Harness &harness, const LayoutGraph &graph, const Cable &c, const QString &name,
                         std::vector<Problem> &problems)
{
    if (!c.twisted && !c.shielded())
        return;
    const std::vector<Route> routes = conductorRoutes(graph, harness, c); // in wireIds order, all or none
    if (routes.size() < 2)
        return; // unrouted conductors are reported on their own
    const QString what = c.twisted ? Tr::tr("twisted cable %1").arg(name) : Tr::tr("shielded cable %1").arg(name);
    auto wireName = [&](size_t i) {
        const auto it = std::find_if(harness.wires.begin(), harness.wires.end(),
                                     [&](const Wire &w) { return w.id == c.wireIds[i]; });
        return it == harness.wires.end() ? c.wireIds[i] : describeWire(harness, *it);
    };
    auto segmentSet = [](const std::vector<QString> &ids) { return QSet<QString>(ids.begin(), ids.end()); };
    // The positions in `route` of the segments in `set` form one unbroken stretch.
    auto unbroken = [](const std::vector<QString> &route, const QSet<QString> &set) {
        int first = -1, last = -1, count = 0;
        for (int i = 0; i < int(route.size()); ++i) {
            if (set.contains(route[size_t(i)])) {
                if (first < 0)
                    first = i;
                last = i;
                ++count;
            }
        }
        return first >= 0 && last - first + 1 == count;
    };

    QSet<QString> shared = segmentSet(routes.front().segmentIds);
    for (size_t i = 1; i < routes.size(); ++i)
        shared &= segmentSet(routes[i].segmentIds);
    if (shared.isEmpty()) {
        problems.push_back({Problem::Kind::CableSplit, c.id,
                            Tr::tr("The wires of %1 share no run in the layout, so it cannot be built as one cable.")
                                .arg(what)});
        return;
    }

    // Mid-run split: a conductor leaves the shared run and comes back to it.
    bool split = false;
    for (const Route &r : routes)
        split = split || !unbroken(r.segmentIds, shared);
    if (split) {
        // Name the conductors off the run most of them share (for a pair: both).
        QHash<QString, int> uses;
        for (const Route &r : routes) {
            for (const QString &id : segmentSet(r.segmentIds))
                ++uses[id];
        }
        QSet<QString> majority;
        for (auto it = uses.cbegin(); it != uses.cend(); ++it) {
            if (it.value() * 2 > int(routes.size()))
                majority.insert(it.key());
        }
        QStringList off;
        for (size_t i = 0; i < routes.size(); ++i) {
            if (!segmentSet(routes[i].segmentIds).contains(majority) || !unbroken(routes[i].segmentIds, majority))
                off << wireName(i);
        }
        problems.push_back({Problem::Kind::CableSplit, c.id,
                            Tr::tr("%1 splits mid-run: %2 leave the cable and rejoin it, so the twist or "
                                   "shield would separate. Route the wires along one run.")
                                .arg(QString(what.at(0).toUpper()) + what.mid(1), off.join(QStringLiteral("; ")))});
        return;
    }

    // The tails past each end of the shared run, keyed by the node where they leave it.
    struct Tail
    {
        size_t conductor;
        std::vector<QString> segmentIds;
    };
    QHash<QString, std::vector<Tail>> tails;
    auto commonNode = [&](const QString &a, const QString &b) {
        const auto [a1, a2] = graph.segmentNodes(a);
        const auto [b1, b2] = graph.segmentNodes(b);
        return (a1 == b1 || a1 == b2) ? a1 : a2;
    };
    for (size_t i = 0; i < routes.size(); ++i) {
        const std::vector<QString> &r = routes[i].segmentIds;
        size_t first = 0, last = r.size() - 1;
        while (!shared.contains(r[first]))
            ++first;
        while (!shared.contains(r[last]))
            --last;
        if (first > 0)
            tails[commonNode(r[first], r[first - 1])].push_back({i, {r.begin(), r.begin() + qsizetype(first)}});
        if (last + 1 < r.size())
            tails[commonNode(r[last], r[last + 1])].push_back({i, {r.begin() + qsizetype(last) + 1, r.end()}});
    }
    QStringList early;
    for (const auto &list : tails) {
        for (const Tail &t : list) {
            if (t.segmentIds.size() > 1)
                early << wireName(t.conductor);
        }
    }
    if (!early.isEmpty()) {
        early.sort();
        problems.push_back({Problem::Kind::CableSplit, c.id,
                            Tr::tr("The wires of %1 break out early: %2 run along other loom segments, outside "
                                   "the cable, before reaching their pin or splice. Move the breakout to where "
                                   "they end, or their splice to the breakout.")
                                .arg(what, early.join(QStringLiteral("; ")))});
        return;
    }

    if (c.shielded()) {
        const auto it = std::find_if(harness.wires.begin(), harness.wires.end(),
                                     [&](const Wire &w) { return w.id == c.shieldWireId; });
        if (it != harness.wires.end()) {
            const Route shield = graph.route(*it);
            if (shield.status == RouteStatus::Ok && !segmentSet(shield.segmentIds).contains(shared)) {
                problems.push_back({Problem::Kind::CableSplit, c.id,
                                    Tr::tr("The shield of %1 leaves the cable's run.").arg(what)});
                return;
            }
        }
    }

    // Fan-out: how far the wires run untwisted past each breakout.
    const std::optional<double> limit = harness.settings.maxUntwistedMm;
    bool unmeasured = false;
    double longest = 0;
    for (const auto &list : tails) {
        for (const Tail &t : list) {
            double mm = 0;
            for (const QString &id : t.segmentIds) {
                const double len = graph.segmentLengthMm(id);
                unmeasured = unmeasured || len <= 0;
                mm += len;
            }
            longest = std::max(longest, mm);
        }
    }
    if (tails.isEmpty())
        return; // every conductor ends on the same items at both ends
    const QString mm = QString::number(longest, 'f', 0);
    if (unmeasured) {
        problems.push_back({Problem::Kind::CableFanOut, c.id,
                            Tr::tr("The untwisted fan-out of %1 past its breakout cannot be checked until its "
                                   "breakout segments have lengths.")
                                .arg(what),
                            Problem::Severity::Incomplete});
    } else if (limit && longest > *limit) {
        problems.push_back({Problem::Kind::CableFanOut, c.id,
                            Tr::tr("The wires of %1 run %2 mm untwisted past a breakout, over the %3 mm limit. "
                                   "Bring the pin or splice closer to the breakout, or carry the cable further.")
                                .arg(what, mm, QString::number(*limit, 'f', 0)),
                            Problem::Severity::Error});
    } else if (!limit) {
        problems.push_back({Problem::Kind::CableFanOut, c.id,
                            Tr::tr("The wires of %1 run up to %2 mm untwisted past a breakout. Set a maximum "
                                   "untwisted length in the harness properties to check it.")
                                .arg(what, mm),
                            Problem::Severity::Warning});
    }
}

} // namespace

std::vector<QString> cableRouteFix(const Harness &harness, const QString &cableId)
{
    const auto cable = std::find_if(harness.cables.begin(), harness.cables.end(),
                                    [&](const Cable &c) { return c.id == cableId; });
    if (cable == harness.cables.end())
        return {};
    auto splits = [&](const Harness &h) {
        std::vector<Problem> found;
        addCableRunProblems(h, LayoutGraph(h), *cable, cable->label, found);
        return std::any_of(found.begin(), found.end(),
                           [](const Problem &p) { return p.kind == Problem::Kind::CableSplit; });
    };
    if (!splits(harness))
        return {};
    std::vector<QString> ids = cable->wireIds;
    if (cable->shielded())
        ids.push_back(cable->shieldWireId);
    Harness cleared = harness;
    std::vector<QString> fix;
    for (Wire &w : cleared.wires) {
        if (std::find(ids.begin(), ids.end(), w.id) != ids.end() && !w.routeSegmentIds.empty()) {
            w.routeSegmentIds.clear();
            fix.push_back(w.id);
        }
    }
    if (fix.empty() || splits(cleared))
        return {};
    return fix;
}

namespace {

void addModuleProblems(const Harness &harness, std::vector<Problem> &problems)
{
    auto moduleName = [&](const QString &id) {
        const Module *m = findModule(harness, id);
        return m && !m->name.isEmpty() ? m->name : id;
    };
    for (const Wire &w : harness.wires) {
        if (!wireCrossesModules(harness, w))
            continue;
        problems.push_back({Problem::Kind::ModuleCrossing, w.id,
                            Tr::tr("Wire %1 runs from module %2 to module %3. A wire stays in its module: "
                                   "carry the circuit across on a bulkhead's mated pins.")
                                .arg(describeWire(harness, w), moduleName(moduleOfEnd(harness, w.endA)),
                                     moduleName(moduleOfEnd(harness, w.endB))),
                            Problem::Severity::Error});
    }
    auto unknown = [&](const QString &itemId, const QString &moduleId, const QString &what) {
        if (!moduleId.isEmpty() && !findModule(harness, moduleId)) {
            problems.push_back({Problem::Kind::UnknownModule, itemId,
                                Tr::tr("%1 names module \"%2\", which is not in the module list.").arg(what, moduleId)});
        }
    };
    for (const Connector &c : harness.connectors)
        unknown(c.id, c.moduleId, Tr::tr("Connector %1").arg(c.label));
    for (const Splice &s : harness.splices)
        unknown(s.id, s.moduleId, Tr::tr("Splice %1").arg(s.label));
    for (const FreeEnd &f : harness.freeEnds)
        unknown(f.id, f.moduleId, describeFreeEnd(f));
}

void addMateProblems(const Harness &harness, std::vector<Problem> &problems)
{
    auto find = [&](const QString &id) -> const Connector * {
        for (const Connector &c : harness.connectors) {
            if (c.id == id)
                return &c;
        }
        return nullptr;
    };
    for (const Connector &c : harness.connectors) {
        if (c.mateId.isEmpty())
            continue;
        auto error = [&](const QString &message) {
            problems.push_back({Problem::Kind::MateMismatch, c.id, message, Problem::Severity::Error});
        };
        const Connector *mate = c.mateId == c.id ? nullptr : find(c.mateId);
        if (!mate) {
            error(Tr::tr("Connector %1 mates with a connector that is not in the harness.").arg(c.label));
            continue;
        }
        if (mate->mateId != c.id) {
            error(Tr::tr("Connector %1 mates with %2, but %2 does not mate with %1.").arg(c.label, mate->label));
            continue;
        }
        // Each pair is checked once, from its first connector in model order.
        if (mate < &c)
            continue;
        if (c.gender != Gender::None && c.gender == mate->gender) {
            problems.push_back({Problem::Kind::MateMismatch, c.id,
                                Tr::tr("Mated connectors %1 and %2 have the same gender.").arg(c.label, mate->label)});
        }
        if (c.pins.size() != mate->pins.size()) {
            problems.push_back({Problem::Kind::MateMismatch, c.id,
                                Tr::tr("Mated connectors %1 and %2 have different cavity counts (%3 and %4).")
                                    .arg(c.label, mate->label)
                                    .arg(c.pins.size())
                                    .arg(mate->pins.size())});
        }
        for (const auto &[side, other] : {std::pair{&c, mate}, std::pair{mate, &c}}) {
            QSet<QString> labels;
            for (const Pin &p : other->pins)
                labels.insert(p.label);
            for (const Pin &p : side->pins) {
                if (labels.contains(p.label) || wiresOnPins(harness, side->id, {p.id}).empty())
                    continue;
                error(Tr::tr("Pin %1 of %2 carries a wire but %3 has no cavity %1 to mate with it.")
                          .arg(p.label, side->label, other->label));
            }
        }
    }
}

} // namespace

std::vector<Problem> findProblems(const Harness &harness, const Library &library, const vehicle::Package *package)
{
    std::vector<Problem> problems;
    const LayoutGraph graph(harness);
    for (const Wire &w : harness.wires) {
        const Route route = graph.route(w);
        if (route.status == RouteStatus::Ok)
            continue;
        const QString reason = routeStatusReason(harness, w, route.status);
        problems.push_back({Problem::Kind::UnroutedWire, w.id,
                            Tr::tr("Wire %1 is not routed: %2.").arg(describeWire(harness, w), reason)});
    }
    addPartProblems(harness, library, problems);
    addModuleProblems(harness, problems);
    addMateProblems(harness, problems);
    auto componentName = [&](const QString &id) {
        for (const Component &c : harness.components) {
            if (c.id == id)
                return c.name.isEmpty() ? Tr::tr("(unnamed)") : c.name;
        }
        return id;
    };
    for (const ComponentClash &c : componentClashes(harness, package)) {
        QString other = componentName(c.otherId);
        if (c.factoryPart) {
            for (const vehicle::Part &p : package->parts) {
                if (p.id == c.otherId)
                    other = p.name.isEmpty() ? p.id : p.name;
            }
        }
        problems.push_back(
            {Problem::Kind::ComponentClash, c.componentId,
             c.factoryPart ? Tr::tr("Component %1 runs into the factory %2 (both drawn as boxes: check on the car).")
                                 .arg(componentName(c.componentId), other)
                           : Tr::tr("Components %1 and %2 run into each other.").arg(componentName(c.componentId), other),
             Problem::Severity::Warning});
    }
    QHash<QString, QString> mountedOn;
    for (const Component &c : harness.components) {
        for (const ComponentPort &port : c.ports) {
            const QString &id = port.connectorId;
            if (id.isEmpty())
                continue;
            const Connector *connector = nullptr;
            for (const Connector &x : harness.connectors) {
                if (x.id == id)
                    connector = &x;
            }
            if (!connector) {
                problems.push_back({Problem::Kind::ComponentConnector, c.id,
                                    Tr::tr("Component %1 lists a connector that is not in the harness.")
                                        .arg(componentName(c.id)),
                                    Problem::Severity::Warning});
            } else if (mountedOn.contains(id)) {
                problems.push_back({Problem::Kind::ComponentConnector, c.id,
                                    Tr::tr("Connector %1 is on both %2 and %3.")
                                        .arg(connector->label, componentName(mountedOn.value(id)), componentName(c.id)),
                                    Problem::Severity::Warning});
            } else {
                mountedOn.insert(id, c.id);
            }
        }
    }
    if (package) {
        for (const PanelCrossing &c : panelCrossings(harness, *package)) {
            QString name;
            for (const LayoutSegment &s : harness.layoutSegments) {
                if (s.id == c.segmentId)
                    name = s.label.isEmpty() ? Tr::tr("(unlabeled)") : s.label;
            }
            QString panel = c.panelId;
            for (const vehicle::Panel &p : package->panels) {
                if (p.id == c.panelId && !p.name.isEmpty())
                    panel = p.name;
            }
            problems.push_back({Problem::Kind::PanelCrossing, c.segmentId,
                                Tr::tr("Layout segment %1 goes through the %2 with no bulkhead or grommet there.")
                                    .arg(name, panel),
                                Problem::Severity::Error});
        }
    }
    for (const LayoutNode &n : harness.layoutNodes) {
        if (!n.autoPlaced)
            continue;
        problems.push_back({Problem::Kind::AutoPlaced, n.id,
                            Tr::tr("%1 was joined to the loom by the app when it got wires: move it in the layout "
                                   "or confirm it.")
                                .arg(layoutRefLabel(harness, n.refId)),
                            Problem::Severity::Incomplete});
    }
    for (const LayoutNode &n : harness.layoutNodes) {
        if (n.vehicleEstimated && n.vehiclePos)
            problems.push_back({Problem::Kind::VehicleEstimate, n.id,
                                Tr::tr("%1 is at a first-estimate spot in the vehicle: place it there by hand, or "
                                       "confirm it (Arrange > Confirm Layout Points).")
                                    .arg(n.refId.isEmpty() ? Tr::tr("A branch point") : layoutRefLabel(harness, n.refId)),
                                Problem::Severity::Incomplete});
    }
    for (const Component &c : harness.components) {
        if (c.vehicleEstimated && c.vehiclePos)
            problems.push_back({Problem::Kind::VehicleEstimate, c.id,
                                Tr::tr("The component %1 is at a first-estimate spot in the vehicle: place it there "
                                       "by hand, or confirm it (Arrange > Confirm Layout Points).")
                                    .arg(c.name),
                                Problem::Severity::Incomplete});
    }
    if (const auto spacing = harness.settings.maxSupportSpacingMm) {
        const Units units = harness.info.units;
        const auto text = [&](double mm) {
            return QStringLiteral("%1 %2").arg(QString::number(mmToUnits(mm, units), 'f', 1), unitsSymbol(units));
        };
        for (const LayoutSegment &s : harness.layoutSegments) {
            const auto longest = longestUnsupportedRunMm(harness, s);
            if (!longest || *longest <= *spacing + 0.5)
                continue;
            const QString name = s.label.isEmpty() ? Tr::tr("(unlabeled)") : s.label;
            problems.push_back({Problem::Kind::SupportSpacing, s.id,
                                Tr::tr("Layout segment %1 runs %2 between supports in the vehicle, over the %3 "
                                       "limit: add a mount (the Vehicle view can suggest them).")
                                    .arg(name, text(*longest), text(*spacing)),
                                Problem::Severity::Warning});
        }
    }
    QHash<QString, int> circuitUses;
    for (const Wire &w : harness.wires) {
        const QString id = w.circuitId.trimmed();
        if (!id.isEmpty() && ++circuitUses[id.toCaseFolded()] == 2) {
            // Reported once per id, on the second wire that uses it.
            problems.push_back({Problem::Kind::DuplicateCircuitId, w.id,
                                Tr::tr("Circuit ID %1 is used by more than one wire.").arg(id)});
        }
    }
    for (const LayoutSegment &s : harness.layoutSegments) {
        if (calc::segmentLengthMm(harness, s) <= 0) {
            const QString name = s.label.isEmpty() ? Tr::tr("(unlabeled)") : s.label;
            problems.push_back({Problem::Kind::SegmentWithoutLength, s.id,
                                Tr::tr("Layout segment %1 has no length.").arg(name)});
        }
    }
    for (const Cable &c : harness.cables) {
        const QString name = c.label.isEmpty() ? Tr::tr("(unlabeled)") : c.label;
        addCableRunProblems(harness, graph, c, name, problems);
        if (c.source == CableSource::Bought && !c.jacketOdMm) {
            problems.push_back({Problem::Kind::CableWithoutDiameter, c.id,
                                Tr::tr("Bought cable %1 has no jacket diameter; bundle sizes count its "
                                       "wires one by one.")
                                    .arg(name)});
        }
    }
    const auto usage = wiresBySegment(harness, graph);
    for (const LayoutSegment &s : harness.layoutSegments) {
        const Sleeving *sleeving = library.sleeving(s.sleevingId);
        if (!sleeving)
            continue;
        const BundleDiameter bundle = bundleDiameter(harness, library, usage.value(s.id));
        if (checkSleeving(*sleeving, bundle.diameterMm, harness.settings.sleevingDiameterMarginPercent)
            == SleevingFit::TooSmall) {
            const QString name = s.label.isEmpty() ? Tr::tr("(unlabeled)") : s.label;
            problems.push_back({Problem::Kind::SleevingTooSmall, s.id,
                                Tr::tr("Sleeving %1 %2 on segment %3 is too small for its bundle.")
                                    .arg(sleeving->family, sleeving->sizeLabel, name)});
        }
    }
    for (Problem &p : problems) {
        switch (p.kind) {
        case Problem::Kind::UnroutedWire:
        case Problem::Kind::DuplicateCircuitId:
        case Problem::Kind::CableSplit:
            p.severity = Problem::Severity::Error;
            break;
        case Problem::Kind::SegmentWithoutLength:
            p.severity = Problem::Severity::Incomplete;
            break;
        default:
            break; // CableFanOut sets its own; the rest are warnings
        }
    }
    return problems;
}

} // namespace tbh::calc
