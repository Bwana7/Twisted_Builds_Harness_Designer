// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Routing a loom along the body: the harness lies against body panels between the points it
// must reach, the way a tensioned bundle tied to the body does. The router samples each panel
// face (both sides, held off the surface by the bundle's standoff, and around each free edge),
// finds the cheapest path through those samples (runs through the air cost more), then pulls
// it taut: points come out wherever the straighter run still lies along the panels and adds
// no free-air length, and corners slide along the panel joints to shorten the run.
// Mounts (clips, clamps, tie mounts) are fixed points the route must pass through.

#include "calc/VehicleFit.h"
#include "model/Harness.h"
#include "vehicle/VehiclePackage.h"

#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace tbh::calc {

struct PanelRouteOptions
{
    double standoffMm = 10;     // bundle center held this far off a panel (its radius plus clearance)
    double gridMm = 40;         // sample spacing on each panel face
    double freeAirPenalty = 4;  // cost factor for runs that do not lie along a panel
    double reachMm = 400;       // how far an end reaches for panel samples (and gaps get bridged)
    QStringList passPanels;     // panels the route may go through (by a grommet)
    std::vector<Box> obstacles; // boxes the route goes around (components, factory parts)
};

struct PanelRoute
{
    // The route between the two ends, ends not included, vias included in order.
    std::vector<vehicle::Vec3> points;
    double lengthMm = 0;   // whole route, ends included
    double freeAirMm = 0;  // of that, the part that does not lie along a panel
    bool ok = false;       // false: no way along the panels; `points` is then empty
    QString problem;
};

// The route from `start` through `vias` (in order) to `end`.
PanelRoute routeAlongPanels(const vehicle::Package &package, const vehicle::Vec3 &start,
                            const vehicle::Vec3 &end, const std::vector<vehicle::Vec3> &vias,
                            const PanelRouteOptions &options);

// The panel a point lies against: within `toleranceMm` of the panel's face held off by
// `standoffMm` on either side, over the panel or no more than `toleranceMm` past one of its
// edges. Empty when it lies against none.
QString supportingPanel(const vehicle::Package &package, const vehicle::Vec3 &p, double standoffMm,
                        double toleranceMm);

// Length of the polyline that does not lie against a panel (sampled every few millimeters).
double freeAirLengthMm(const vehicle::Package &package, const std::vector<vehicle::Vec3> &polyline,
                       double standoffMm, double toleranceMm);

// Where mounts go on a route (ends included) so that no run between supports is longer than
// `maxSpacingMm`. The route's two ends count as supports, and so do `existingAlongMm` (mounts
// already on it, by distance from its start). A new mount goes at the furthest point of each
// over-long run that is no more than the spacing on and lies against a panel; a run with no
// such point gets none there (the caller reports it). Returned by distance along the route.
struct MountSpot
{
    vehicle::Vec3 at;
    double alongMm = 0;
    QString panelId;
};
std::vector<MountSpot> suggestMountSpots(const vehicle::Package &package, const std::vector<vehicle::Vec3> &route,
                                         double maxSpacingMm, const std::vector<double> &existingAlongMm,
                                         double standoffMm);

// The obstacles for routing in `harness`: its placed components and the package's factory parts.
std::vector<Box> routingObstacles(const Harness &harness, const vehicle::Package &package);

} // namespace tbh::calc
