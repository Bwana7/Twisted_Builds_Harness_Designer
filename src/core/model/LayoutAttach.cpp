// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/LayoutAttach.h"

#include "model/Queries.h"

#include <QCoreApplication>
#include <QHash>
#include <QLineF>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <queue>

namespace tbh {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("tbh::LayoutAttach", text);
}

struct Item
{
    QString id;
    QString label;
    QString module;
    LayoutNodeType type = LayoutNodeType::Connector;
};

std::vector<Item> itemsOf(const Harness &h)
{
    std::vector<Item> out;
    for (const Connector &c : h.connectors)
        out.push_back({c.id, c.label, c.moduleId, LayoutNodeType::Connector});
    for (const Splice &s : h.splices)
        out.push_back({s.id, s.label, s.moduleId, LayoutNodeType::Splice});
    for (const FreeEnd &f : h.freeEnds)
        out.push_back({f.id, f.label.isEmpty() ? describeFreeEnd(f) : f.label, f.moduleId, layoutNodeTypeFor(f.kind)});
    return out;
}

const LayoutNode *nodeOfRef(const Harness &h, const QString &ref)
{
    for (const LayoutNode &n : h.layoutNodes) {
        if (n.refId == ref || std::find(n.sharedRefIds.begin(), n.sharedRefIds.end(), ref) != n.sharedRefIds.end())
            return &n;
    }
    return nullptr;
}

const LayoutNode *nodeById(const Harness &h, const QString &id)
{
    for (const LayoutNode &n : h.layoutNodes) {
        if (n.id == id)
            return &n;
    }
    return nullptr;
}

// The branch point nearest `start` along the loom (fewest millimeters, a segment of no length
// counting as one), not going past a connector; empty when none is in reach.
QString nearestBranch(const Harness &h, const QString &start)
{
    QHash<QString, std::vector<std::pair<QString, double>>> next;
    for (const LayoutSegment &s : h.layoutSegments) {
        const double w = std::max(1.0, s.lengthMm);
        next[s.nodeA].push_back({s.nodeB, w});
        next[s.nodeB].push_back({s.nodeA, w});
    }
    QHash<QString, double> best;
    using Entry = std::pair<double, QString>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    best.insert(start, 0);
    queue.push({0, start});
    while (!queue.empty()) {
        const auto [d, id] = queue.top();
        queue.pop();
        if (d > best.value(id, std::numeric_limits<double>::infinity()))
            continue;
        const LayoutNode *node = nodeById(h, id);
        if (!node)
            continue;
        if (id != start && node->type == LayoutNodeType::Branch)
            return id;
        if (id != start && node->type == LayoutNodeType::Connector)
            continue; // not past a connector (a bulkhead half leads into another module)
        for (const auto &[to, w] : next.value(id)) {
            if (d + w < best.value(to, std::numeric_limits<double>::infinity())) {
                best[to] = d + w;
                queue.push({d + w, to});
            }
        }
    }
    return {};
}

// A spot beside `anchor` in the widest gap between the segments already at it, clear of
// other points.
QPointF spotBeside(const Harness &h, const LayoutNode &anchor)
{
    std::vector<double> angles;
    for (const LayoutSegment &s : h.layoutSegments) {
        const QString other = s.nodeA == anchor.id ? s.nodeB : s.nodeB == anchor.id ? s.nodeA : QString();
        if (other.isEmpty())
            continue;
        if (const LayoutNode *o = nodeById(h, other)) {
            const QPointF d = o->position - anchor.position;
            if (std::hypot(d.x(), d.y()) > 1e-6)
                angles.push_back(std::atan2(d.y(), d.x()));
        }
    }
    double angle = 0;
    if (angles.size() == 1) {
        angle = angles[0] + std::numbers::pi;
    } else if (angles.size() > 1) {
        std::sort(angles.begin(), angles.end());
        double widest = -1;
        for (size_t i = 0; i < angles.size(); ++i) {
            const double a = angles[i];
            const double b = i + 1 < angles.size() ? angles[i + 1] : angles[0] + 2 * std::numbers::pi;
            if (b - a > widest) {
                widest = b - a;
                angle = (a + b) / 2;
            }
        }
    }
    const QPointF dir(std::cos(angle), std::sin(angle));
    for (double r = 120; r < 1000; r += 60) {
        const QPointF at = anchor.position + dir * r;
        const bool clear = std::none_of(h.layoutNodes.begin(), h.layoutNodes.end(), [&](const LayoutNode &n) {
            return QLineF(n.position, at).length() < 40;
        });
        if (clear)
            return at;
    }
    return anchor.position + dir * 120;
}

} // namespace

LayoutAttach attachToLoom(Harness &h, const QSet<QString> &itemIds)
{
    LayoutAttach out;
    const std::vector<Item> items = itemsOf(h);
    QHash<QString, const Item *> itemById;
    for (const Item &i : items)
        itemById.insert(i.id, &i);
    QHash<QString, QHash<QString, int>> shared; // item -> wired neighbour -> wires
    for (const Wire &w : h.wires) {
        const QString a = wireEndItemId(w.endA), b = wireEndItemId(w.endB);
        if (a == b || !itemById.contains(a) || !itemById.contains(b))
            continue;
        ++shared[a][b];
        ++shared[b][a];
    }
    bool progress = true;
    while (progress) {
        progress = false;
        for (const Item &x : items) {
            if ((!itemIds.isEmpty() && !itemIds.contains(x.id)) || !shared.contains(x.id) || nodeOfRef(h, x.id))
                continue;
            const Item *best = nullptr;
            int most = 0;
            for (const Item &n : items) { // model order: ties go to the first
                const int wires = shared[x.id].value(n.id);
                if (wires <= most || !nodeOfRef(h, n.id))
                    continue;
                if (!x.module.isEmpty() && !n.module.isEmpty() && x.module != n.module)
                    continue;
                best = &n;
                most = wires;
            }
            if (!best)
                continue;
            const LayoutNode *start = nodeOfRef(h, best->id);
            const QString branch = nearestBranch(h, start->id);
            const LayoutNode anchor = *(branch.isEmpty() ? start : nodeById(h, branch));
            LayoutNode node;
            node.id = newId();
            node.type = x.type;
            node.refId = x.id;
            node.position = spotBeside(h, anchor);
            node.autoPlaced = true;
            LayoutSegment segment;
            segment.id = newId();
            segment.nodeA = anchor.id;
            segment.nodeB = node.id;
            h.layoutNodes.push_back(node);
            h.layoutSegments.push_back(segment);
            out.nodeIds.push_back(node.id);
            out.segmentIds.push_back(segment.id);
            const QString name = x.label.isEmpty() ? tr("(unlabeled)") : x.label;
            const QString by = best->label.isEmpty() ? tr("(unlabeled)") : best->label;
            out.notes << (branch.isEmpty() ? tr("%1 joins the loom at %2.").arg(name, by)
                                           : tr("%1 joins the loom at the branch nearest %2.").arg(name, by));
            progress = true;
        }
    }
    return out;
}

} // namespace tbh
