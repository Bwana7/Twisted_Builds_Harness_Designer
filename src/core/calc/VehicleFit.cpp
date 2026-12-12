// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/VehicleFit.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace tbh::calc {

using vehicle::Vec3;

namespace {

Vec3 add(const Vec3 &a, const Vec3 &b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 sub(const Vec3 &a, const Vec3 &b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 scale(const Vec3 &a, double s)
{
    return {a.x * s, a.y * s, a.z * s};
}

double dot(const Vec3 &a, const Vec3 &b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 cross(const Vec3 &a, const Vec3 &b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double length(const Vec3 &a)
{
    return std::sqrt(dot(a, a));
}

Vec3 unit(const Vec3 &a)
{
    const double len = length(a);
    return len > 0 ? scale(a, 1 / len) : Vec3{0, 0, 1};
}

double component(const Vec3 &v, int axis)
{
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

// Half the box's extent along `axis`.
double radius(const Box &b, const Vec3 &axis)
{
    double r = 0;
    for (int i = 0; i < 3; ++i)
        r += std::abs(dot(b.axis[i], axis)) * component(b.half, i);
    return r;
}

} // namespace

void componentAxes(const Vec3 &upIn, double turnDeg, Vec3 axes[3])
{
    const Vec3 z = unit(upIn);
    Vec3 reference{1, 0, 0};
    for (const Vec3 &candidate : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}) {
        if (std::abs(dot(candidate, z)) < 0.7) {
            reference = candidate;
            break;
        }
    }
    Vec3 x = unit(sub(reference, scale(z, dot(reference, z))));
    Vec3 y = cross(z, x);
    const double a = turnDeg * std::numbers::pi / 180;
    const Vec3 turnedX = add(scale(x, std::cos(a)), scale(y, std::sin(a)));
    y = cross(z, turnedX);
    axes[0] = turnedX;
    axes[1] = y;
    axes[2] = z;
}

std::optional<Box> componentBox(const Component &component)
{
    if (!component.vehiclePos)
        return std::nullopt;
    Box b;
    b.center = *component.vehiclePos;
    componentAxes(component.up, component.turnDeg, b.axis);
    b.half = scale(component.sizeMm, 0.5);
    return b;
}

Box partBox(const vehicle::Part &part)
{
    Box b;
    b.center = part.center;
    b.half = scale(part.size, 0.5);
    return b;
}

std::vector<Vec3> componentConnectorPoints(const Component &c)
{
    std::vector<Vec3> out;
    const auto box = componentBox(c);
    if (!box)
        return out;
    // The face's outward axis and the axis the connectors spread along.
    int out_axis = 0, along = 1;
    double sign = 1;
    switch (c.connectorFace) {
    case ComponentFace::End:
        break;
    case ComponentFace::OtherEnd:
        sign = -1;
        break;
    case ComponentFace::Side:
        out_axis = 1;
        along = 0;
        break;
    case ComponentFace::Top:
        out_axis = 2;
        along = 0;
        break;
    }
    const Vec3 face = add(box->center, scale(box->axis[out_axis], sign * component(box->half, out_axis)));
    const double extent = 2 * component(box->half, along);
    const size_t n = c.connectorIds.size();
    for (size_t i = 0; i < n; ++i) {
        const double s = ((double(i) + 0.5) / double(n) - 0.5) * extent;
        out.push_back(add(face, scale(box->axis[along], s)));
    }
    return out;
}

Vec3 componentCenterOn(const Vec3 &sizeMm, const Vec3 &at, const Vec3 &normal)
{
    return add(at, scale(unit(normal), sizeMm.z / 2));
}

bool boxesOverlap(const Box &a, const Box &b, double toleranceMm)
{
    std::vector<Vec3> axes;
    for (int i = 0; i < 3; ++i) {
        axes.push_back(a.axis[i]);
        axes.push_back(b.axis[i]);
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const Vec3 c = cross(a.axis[i], b.axis[j]);
            if (length(c) > 1e-9)
                axes.push_back(unit(c));
        }
    }
    const Vec3 d = sub(b.center, a.center);
    for (const Vec3 &axis : axes) {
        if (std::abs(dot(d, axis)) >= radius(a, axis) + radius(b, axis) - toleranceMm)
            return false; // a gap (or less than the tolerance of overlap) along this axis
    }
    return true;
}

std::optional<std::pair<BoxHit, BoxHit>> rayThroughBox(const Box &box, const Vec3 &origin, const Vec3 &direction)
{
    BoxHit in{-std::numeric_limits<double>::max(), {}};
    BoxHit out{std::numeric_limits<double>::max(), {}};
    const Vec3 p = sub(origin, box.center);
    for (int i = 0; i < 3; ++i) {
        const double o = dot(p, box.axis[i]);
        const double d = dot(direction, box.axis[i]);
        const double h = component(box.half, i);
        if (std::abs(d) < 1e-12) {
            if (o < -h || o > h)
                return std::nullopt;
            continue;
        }
        double t0 = (-h - o) / d, t1 = (h - o) / d;
        Vec3 n0 = scale(box.axis[i], -1), n1 = box.axis[i];
        if (t0 > t1) {
            std::swap(t0, t1);
            std::swap(n0, n1);
        }
        if (t0 > in.t)
            in = {t0, n0};
        if (t1 < out.t)
            out = {t1, n1};
        if (in.t > out.t)
            return std::nullopt;
    }
    return std::pair{in, out};
}

std::vector<ComponentClash> componentClashes(const Harness &harness, const vehicle::Package *package)
{
    std::vector<ComponentClash> out;
    for (size_t i = 0; i < harness.components.size(); ++i) {
        const Component &c = harness.components[i];
        const auto box = componentBox(c);
        if (!box)
            continue;
        if (package) {
            for (const vehicle::Part &part : package->parts) {
                if (boxesOverlap(*box, partBox(part)))
                    out.push_back({c.id, part.id, true});
            }
        }
        for (size_t j = i + 1; j < harness.components.size(); ++j) {
            const auto other = componentBox(harness.components[j]);
            if (other && boxesOverlap(*box, *other))
                out.push_back({c.id, harness.components[j].id, false});
        }
    }
    return out;
}

} // namespace tbh::calc
