// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Parts as boxes in the vehicle: the components being added (Harness::components) and the
// factory components of the vehicle package. Where a component's connectors sit, and which
// boxes run into each other.

#include "model/Harness.h"
#include "vehicle/VehiclePackage.h"

#include <optional>
#include <vector>

namespace tbh::calc {

// A box that may be turned: center, three unit axes, half its size along each.
struct Box
{
    vehicle::Vec3 center;
    vehicle::Vec3 axis[3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    vehicle::Vec3 half;
};

// The component's axes from where it mounts (Component::up) and its turn: z along up; x the
// first of the vehicle's x, y, z that is not near up, laid flat on the mounting surface (so
// on a firewall or side panel the box's length runs level), then turned by turnDeg.
void componentAxes(const vehicle::Vec3 &up, double turnDeg, vehicle::Vec3 axes[3]);
// Null if the component is not placed.
std::optional<Box> componentBox(const Component &component);
Box partBox(const vehicle::Part &part);
// Where the component's connectors sit, in Component::connectorIds order: spread evenly over
// its connector face, at the middle of the face's other direction.
std::vector<vehicle::Vec3> componentConnectorPoints(const Component &component);
// The center a component of `sizeMm` takes when set with its bottom on a surface at `at`
// whose outward normal is `normal`.
vehicle::Vec3 componentCenterOn(const vehicle::Vec3 &sizeMm, const vehicle::Vec3 &at, const vehicle::Vec3 &normal);

// Whether two boxes run into each other by more than `toleranceMm` (boxes that only touch,
// as a part mounted against another, do not).
bool boxesOverlap(const Box &a, const Box &b, double toleranceMm = 1);

struct BoxHit
{
    double t = 0;          // along the ray (origin + t * direction, direction a unit vector)
    vehicle::Vec3 normal;  // of the face hit, pointing out of the box
};
// Where a ray enters the box and where it leaves it (both may be behind the origin).
std::optional<std::pair<BoxHit, BoxHit>> rayThroughBox(const Box &box, const vehicle::Vec3 &origin,
                                                       const vehicle::Vec3 &direction);

struct ComponentClash
{
    QString componentId;
    QString otherId;     // a component, or a factory part of the package
    bool factoryPart = false;
};
// Placed components that run into a factory component (with the package) or into each other.
std::vector<ComponentClash> componentClashes(const Harness &harness, const vehicle::Package *package);

} // namespace tbh::calc
