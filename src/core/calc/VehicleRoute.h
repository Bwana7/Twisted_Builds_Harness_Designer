// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The harness in the vehicle: layout nodes placed in the body (LayoutNode::vehiclePos) and
// segments routed through points (LayoutSegment::vehiclePath). Lengths come from the routes,
// and a route through a body panel needs a bulkhead or a grommet there.

#include "model/Harness.h"
#include "vehicle/VehiclePackage.h"

#include <optional>
#include <vector>

namespace tbh::calc {

// The segment's route in the vehicle: node A, its route points, node B. Nullopt unless
// both nodes are placed.
std::optional<std::vector<vehicle::Vec3>> segmentRoute3d(const Harness &harness, const LayoutSegment &segment);
// Length of that route in millimeters.
std::optional<double> segmentLength3dMm(const Harness &harness, const LayoutSegment &segment);
double polylineLengthMm(const std::vector<vehicle::Vec3> &points);

// The point `alongMm` along a route (clamped to its ends), and how many of the route's
// points come before it: route[0..before-1] are on the start side.
struct RouteCut
{
    vehicle::Vec3 at;
    size_t before = 1;
};
RouteCut cutRoute(const std::vector<vehicle::Vec3> &route, double alongMm);
// Where in a segment's route points (LayoutSegment::vehiclePath, 0..size) a new point `p`
// adds the least length, given the whole route (node A, the points, node B).
size_t routeInsertIndex(const std::vector<vehicle::Vec3> &route, const vehicle::Vec3 &p);

// Unit normal of a panel (from its first three points that are not in line); zero when the
// points are all in line.
vehicle::Vec3 panelNormal(const vehicle::Package &package, const vehicle::Panel &panel);
// Where the straight run a-b passes through the panel's polygon, strictly inside the run:
// more than `endGapMm` from both ends (an end placed against the panel is not a crossing).
std::optional<vehicle::Vec3> runThroughPanel(const vehicle::Package &package, const vehicle::Panel &panel,
                                             const vehicle::Vec3 &a, const vehicle::Vec3 &b, double endGapMm = 5);
// Distance along a ray (origin + t * direction, direction need not be unit) to where it
// meets the panel's polygon; nullopt when it misses or the panel is behind.
std::optional<double> rayToPanel(const vehicle::Package &package, const vehicle::Panel &panel,
                                 const vehicle::Vec3 &origin, const vehicle::Vec3 &direction);

struct PanelCrossing
{
    QString segmentId;
    QString panelId;
    vehicle::Vec3 at;
    double alongMm = 0; // from the segment's node A along its route
};
// Where the segment's route goes through body panels, in route order, grommets included.
std::vector<PanelCrossing> segmentCrossings(const Harness &harness, const LayoutSegment &segment,
                                            const vehicle::Package &package);
// Every place a routed segment goes through a body panel it is not marked to go through by
// a grommet (LayoutSegment::grommetPanels), in segment then route order. A bulkhead is not a
// crossing: its two mated halves end the segments on either side of the panel.
std::vector<PanelCrossing> panelCrossings(const Harness &harness, const vehicle::Package &package);

} // namespace tbh::calc
