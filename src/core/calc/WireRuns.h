// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <vector>

namespace tbh::calc {

// Where each schematic wire's vertical run goes (Arrange > Untangle Wire Runs).
//
// A schematic wire leaves each end, turns at `a` (end A) or `b` (end B), and runs across to
// its vertical run at x, along it, and across to the other end: a -> (x, a.y) -> (x, b.y) -> b.
// untangleRuns() picks x for every wire marked `move`, from a kRunStep grid reaching 200 past
// the leftmost and rightmost turn points, by these rules in order:
//   1. no leg crosses another item's outline (`obstacles`, grown by kItemClearance), and no line
//      touches or runs over a line of a different net: vertical runs closer than kRunGap with
//      overlapping heights (kRunGap margin), or horizontal legs closer than kLegGap in y and
//      within kLegReach in x. A +12 V run drawn through a ground symbol reads as a dead short.
//   2. fewest runs on top of runs of the same net;
//   3. least detour outside the span between the turn points;
//   4. closest to halfway (the drawing's default).
// Taller runs are placed first. Wires not moved keep their x and are lines to stay clear of.
// The same rule as tools/wireviz2tbh (_route_wires), which places runs when it writes a file.
struct RunWire
{
    QString id;
    QString net;      // wires joined at a pin, splice or free end share a net
    QPointF a;        // turn point at end A
    QPointF b;        // turn point at end B
    QStringList ends; // ids of the obstacles at its ends; the wire may touch those
    qreal x = 0;      // run x now; kept when `move` is false
    bool move = true;
};

struct RunObstacle
{
    QString id;
    QRectF rect; // outline, already grown by kItemClearance
};

struct PlacedRun
{
    QString wireId;
    qreal x = 0;
    QStringList crosses;  // obstacles a leg still crosses (none where it could avoid them)
    bool touches = false; // still touches or overlies a line of another net
};

inline constexpr qreal kRunStep = 10;
inline constexpr qreal kRunReach = 200;
inline constexpr qreal kRunGap = 10;
inline constexpr qreal kLegGap = 8;
inline constexpr qreal kLegReach = 80;
inline constexpr qreal kItemClearance = 8;

// One entry per moved wire, in the order placed.
std::vector<PlacedRun> untangleRuns(const std::vector<RunWire> &wires, const std::vector<RunObstacle> &obstacles);

} // namespace tbh::calc
