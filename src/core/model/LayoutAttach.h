// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Keeping the layout in step with the schematic: an item that gets wires in the schematic but
// is not in the layout joins its module's loom, so its wires route at once. Its layout point
// is flagged (LayoutNode::autoPlaced) until it is moved or confirmed, and its new segment has
// no length until one is entered or routed in the vehicle.

#include "model/Harness.h"

#include <QSet>
#include <QStringList>

#include <vector>

namespace tbh {

struct LayoutAttach
{
    std::vector<QString> nodeIds;    // layout points added
    std::vector<QString> segmentIds; // segments added, one per point
    QStringList notes;               // "J5 joins the loom at B_ECU."
};

// For each connector, splice or free end that has wires and no layout point (only those in
// `itemIds`, when given): finds the item it shares the most wires with that is in the layout
// and in the same module (or either has none), walks the loom from that item's point to the
// nearest branch point without going past a connector, and adds a point for the item beside
// it, in the widest gap between the segments already there, joined by a segment of no length.
// With no branch point in reach it joins the neighbour's point itself. Items that reach the
// layout only through other new items are attached after them. Items with no wired neighbour
// in the layout are left out.
LayoutAttach attachToLoom(Harness &harness, const QSet<QString> &itemIds = {});

} // namespace tbh
