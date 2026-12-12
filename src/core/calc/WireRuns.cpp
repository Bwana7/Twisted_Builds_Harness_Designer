// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/WireRuns.h"

#include <algorithm>
#include <cmath>

namespace tbh::calc {

namespace {

struct VerticalLine
{
    qreal x, lo, hi;
};

struct HorizontalLine
{
    qreal y, lo, hi;
    QPointF from; // the turn point it leaves
    QString item; // the item at that end, if known
};

bool samePoint(const QPointF &a, const QPointF &b)
{
    return std::abs(a.x() - b.x()) < 0.5 && std::abs(a.y() - b.y()) < 0.5;
}

// Does the segment (ax, ay)-(bx, by) pass through the inside of `r`?
bool crosses(const QRectF &r, qreal ax, qreal ay, qreal bx, qreal by)
{
    return std::min(ax, bx) < r.right() && std::max(ax, bx) > r.left() && std::min(ay, by) < r.bottom()
           && std::max(ay, by) > r.top();
}

} // namespace

std::vector<PlacedRun> untangleRuns(const std::vector<RunWire> &wires, const std::vector<RunObstacle> &obstacles)
{
    std::vector<VerticalLine> runs;
    std::vector<HorizontalLine> legs;
    auto addLines = [&](const RunWire &w, qreal x) {
        runs.push_back({x, std::min(w.a.y(), w.b.y()), std::max(w.a.y(), w.b.y())});
        legs.push_back({w.a.y(), std::min(w.a.x(), x), std::max(w.a.x(), x), w.a, w.ends.value(0)});
        legs.push_back({w.b.y(), std::min(w.b.x(), x), std::max(w.b.x(), x), w.b, w.ends.value(1)});
    };
    std::vector<size_t> order;
    for (size_t i = 0; i < wires.size(); ++i) {
        if (wires[i].move)
            order.push_back(i);
        else
            addLines(wires[i], wires[i].x);
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t l, size_t r) {
        return std::abs(wires[l].a.y() - wires[l].b.y()) > std::abs(wires[r].a.y() - wires[r].b.y());
    });

    std::vector<PlacedRun> placed;
    for (const size_t i : order) {
        const RunWire &w = wires[i];
        const QPointF a = w.a;
        const QPointF b = w.b;
        const qreal ylo = std::min(a.y(), b.y());
        const qreal yhi = std::max(a.y(), b.y());
        const qreal lo = std::min(a.x(), b.x());
        const qreal hi = std::max(a.x(), b.x());
        const qreal mid = (a.x() + b.x()) / 2;
        std::vector<const RunObstacle *> others;
        for (const RunObstacle &o : obstacles) {
            if (!w.ends.contains(o.id))
                others.push_back(&o);
        }
        auto crossed = [&](qreal x, QStringList *ids) {
            int n = 0;
            for (const RunObstacle *o : others) {
                if (crosses(o->rect, a.x(), a.y(), x, a.y()) || crosses(o->rect, x, a.y(), x, b.y())
                    || crosses(o->rect, x, b.y(), b.x(), b.y())) {
                    ++n;
                    if (ids)
                        ids->append(o->id);
                }
            }
            return n;
        };
        auto touching = [&](qreal x) {
            int n = 0;
            for (const VerticalLine &r : runs) {
                if (std::abs(r.x - x) < kRunGap && r.lo < yhi + kRunGap && r.hi > ylo - kRunGap)
                    ++n;
            }
            for (int e = 0; e < 2; ++e) {
                const QPointF end = e ? b : a;
                const QString item = w.ends.value(e);
                const qreal xlo = std::min(end.x(), x);
                const qreal xhi = std::max(end.x(), x);
                for (const HorizontalLine &l : legs) {
                    // Legs leaving one item on opposite sides meet across it: a wire through.
                    const bool across = !item.isEmpty() && l.item == item && (l.hi <= xlo || l.lo >= xhi);
                    if (!across && !samePoint(l.from, end) && std::abs(l.y - end.y()) < kLegGap
                        && l.lo < xhi + kLegReach && l.hi > xlo - kLegReach)
                        ++n;
                }
            }
            return n;
        };

        const qreal first = std::floor(lo / kRunStep) * kRunStep - kRunReach;
        const qreal last = std::floor(hi / kRunStep) * kRunStep + kRunReach;
        qreal bestX = mid;
        qreal bestScore = 0;
        bool found = false;
        for (qreal x = first; x <= last + 1e-9; x += kRunStep) {
            const int bad = crossed(x, nullptr) + touching(x);
            const qreal detour = std::max({qreal(0), lo - x, x - hi});
            const qreal score = bad * 1000.0 + detour * 2 + std::abs(x - mid) * 0.01;
            if (!found || score < bestScore) {
                bestScore = score;
                bestX = x;
                found = true;
            }
        }
        PlacedRun result{w.id, bestX, {}, touching(bestX) > 0};
        crossed(bestX, &result.crosses);
        placed.push_back(result);
        addLines(w, bestX);
    }
    return placed;
}

} // namespace tbh::calc
