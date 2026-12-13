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
// Where each of the component's ports sits, in Component::ports order (none if it is not
// placed): on its face at its spot. A port with no face counts as on the end; ports on a face
// with no `across` spread evenly along it, and no `up` is the face's middle.
std::vector<vehicle::Vec3> componentPortPoints(const Component &component);
// A face's outward axis (0 x, 1 y, 2 z) and sign, and its across and up axes. acrossRight is
// +1 where the across axis points to your right as you face the face (with its up axis up),
// -1 where it points to your left: ComponentDialog shows `across` as right of center.
struct FaceAxes
{
    int out = 0;
    double sign = 1;
    int across = 1;
    int up = 2;
    double acrossRight = 1;
};
FaceAxes faceAxes(ComponentFace face);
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
