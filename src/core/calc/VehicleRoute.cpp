// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/VehicleRoute.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tbh::calc {

using vehicle::Vec3;

namespace {

Vec3 operator-(const Vec3 &a, const Vec3 &b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 operator+(const Vec3 &a, const Vec3 &b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 operator*(const Vec3 &a, double s)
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

std::vector<Vec3> corners(const vehicle::Package &package, const vehicle::Panel &panel)
{
    std::vector<Vec3> out;
    for (const QString &id : panel.points) {
        if (const vehicle::RefPoint *p = package.point(id))
            out.push_back(p->mm);
    }
    return out;
}

// Whether `p`, on the plane of the convex polygon `poly` (normal `n`), lies inside it.
bool inside(const std::vector<Vec3> &poly, const Vec3 &n, const Vec3 &p)
{
    int sign = 0;
    for (size_t i = 0; i < poly.size(); ++i) {
        const Vec3 &a = poly[i];
        const Vec3 &b = poly[(i + 1) % poly.size()];
        const double side = dot(cross(b - a, p - a), n);
        if (std::abs(side) < 1e-9)
            continue;
        const int s = side > 0 ? 1 : -1;
        if (sign == 0)
            sign = s;
        else if (s != sign)
            return false;
    }
    return true;
}

} // namespace

std::optional<std::vector<Vec3>> segmentRoute3d(const Harness &harness, const LayoutSegment &segment)
{
    const LayoutNode *a = nullptr;
    const LayoutNode *b = nullptr;
    for (const LayoutNode &n : harness.layoutNodes) {
        if (n.id == segment.nodeA)
            a = &n;
        if (n.id == segment.nodeB)
            b = &n;
    }
    if (!a || !b || !a->vehiclePos || !b->vehiclePos)
        return std::nullopt;
    std::vector<Vec3> route{*a->vehiclePos};
    route.insert(route.end(), segment.vehiclePath.begin(), segment.vehiclePath.end());
    route.push_back(*b->vehiclePos);
    return route;
}

double polylineLengthMm(const std::vector<Vec3> &points)
{
    double total = 0;
    for (size_t i = 0; i + 1 < points.size(); ++i)
        total += length(points[i + 1] - points[i]);
    return total;
}

std::optional<double> segmentLength3dMm(const Harness &harness, const LayoutSegment &segment)
{
    const auto route = segmentRoute3d(harness, segment);
    if (!route)
        return std::nullopt;
    return polylineLengthMm(*route);
}

LengthSource segmentLengthSource(const Harness &harness, const LayoutSegment &segment)
{
    if (segment.lengthLocked)
        return LengthSource::Measured;
    return segmentRoute3d(harness, segment) ? LengthSource::Route : LengthSource::Entered;
}

double segmentLengthMm(const Harness &harness, const LayoutSegment &segment)
{
    if (!segment.lengthLocked) {
        if (const auto routed = segmentLength3dMm(harness, segment))
            return *routed;
    }
    return segment.lengthMm;
}

Vec3 panelNormal(const vehicle::Package &package, const vehicle::Panel &panel)
{
    const std::vector<Vec3> poly = corners(package, panel);
    for (size_t i = 2; i < poly.size(); ++i) {
        const Vec3 n = cross(poly[1] - poly[0], poly[i] - poly[0]);
        const double len = length(n);
        if (len > 1e-9)
            return n * (1 / len);
    }
    return {};
}

std::optional<Vec3> runThroughPanel(const vehicle::Package &package, const vehicle::Panel &panel, const Vec3 &a,
                                    const Vec3 &b, double endGapMm)
{
    const std::vector<Vec3> poly = corners(package, panel);
    const Vec3 n = panelNormal(package, panel);
    if (poly.size() < 3 || length(n) == 0)
        return std::nullopt;
    const double da = dot(a - poly[0], n);
    const double db = dot(b - poly[0], n);
    if ((da > 0) == (db > 0) || da == db)
        return std::nullopt; // both ends on one side
    const double t = da / (da - db);
    const Vec3 at = a + (b - a) * t;
    if (length(at - a) <= endGapMm || length(at - b) <= endGapMm)
        return std::nullopt;
    if (!inside(poly, n, at))
        return std::nullopt;
    return at;
}

std::optional<double> rayToPanel(const vehicle::Package &package, const vehicle::Panel &panel, const Vec3 &origin,
                                 const Vec3 &direction)
{
    const std::vector<Vec3> poly = corners(package, panel);
    const Vec3 n = panelNormal(package, panel);
    const double denom = dot(direction, n);
    if (poly.size() < 3 || std::abs(denom) < 1e-12)
        return std::nullopt;
    const double t = dot(poly[0] - origin, n) / denom;
    if (t < 0)
        return std::nullopt;
    if (!inside(poly, n, origin + direction * t))
        return std::nullopt;
    return t;
}

double distanceAlongRoute(const std::vector<Vec3> &route, const Vec3 &p)
{
    double best = std::numeric_limits<double>::infinity(), bestAlong = 0, along = 0;
    for (size_t i = 0; i + 1 < route.size(); ++i) {
        const Vec3 d = route[i + 1] - route[i];
        const double l2 = dot(d, d);
        const double t = l2 > 0 ? std::clamp(dot(p - route[i], d) / l2, 0.0, 1.0) : 0.0;
        const Vec3 q = route[i] + d * t;
        const double gap = length(p - q);
        const double l = std::sqrt(l2);
        if (gap < best) {
            best = gap;
            bestAlong = along + l * t;
        }
        along += l;
    }
    return bestAlong;
}

std::optional<double> longestUnsupportedRunMm(const Harness &harness, const LayoutSegment &segment)
{
    const auto route = segmentRoute3d(harness, segment);
    if (!route)
        return std::nullopt;
    std::vector<double> supports{0, polylineLengthMm(*route)};
    for (const LayoutAccessory &a : harness.accessories) {
        if (a.kind == AccessoryKind::Mount && a.segmentId == segment.id && a.vehiclePos)
            supports.push_back(distanceAlongRoute(*route, *a.vehiclePos));
    }
    std::sort(supports.begin(), supports.end());
    double longest = 0;
    for (size_t i = 0; i + 1 < supports.size(); ++i)
        longest = std::max(longest, supports[i + 1] - supports[i]);
    return longest;
}

RouteCut cutRoute(const std::vector<Vec3> &route, double alongMm)
{
    if (route.empty())
        return {};
    double walked = 0;
    for (size_t i = 0; i + 1 < route.size(); ++i) {
        const double run = length(route[i + 1] - route[i]);
        if (alongMm <= walked + run || i + 2 == route.size()) {
            const double t = run > 0 ? std::clamp((alongMm - walked) / run, 0.0, 1.0) : 0.0;
            return {route[i] + (route[i + 1] - route[i]) * t, i + 1};
        }
        walked += run;
    }
    return {route.front(), 1};
}

size_t routeInsertIndex(const std::vector<Vec3> &route, const Vec3 &p)
{
    size_t best = 0;
    double bestCost = std::numeric_limits<double>::max();
    for (size_t i = 0; i + 1 < route.size(); ++i) {
        const double cost = length(p - route[i]) + length(route[i + 1] - p) - length(route[i + 1] - route[i]);
        if (cost < bestCost) {
            bestCost = cost;
            best = i;
        }
    }
    return best;
}

std::vector<PanelCrossing> segmentCrossings(const Harness &harness, const LayoutSegment &segment,
                                            const vehicle::Package &package)
{
    std::vector<PanelCrossing> out;
    const auto route = segmentRoute3d(harness, segment);
    if (!route)
        return out;
    for (const vehicle::Panel &panel : package.panels) {
        double walked = 0;
        for (size_t i = 0; i + 1 < route->size(); ++i) {
            if (const auto at = runThroughPanel(package, panel, (*route)[i], (*route)[i + 1])) {
                out.push_back({segment.id, panel.id, *at, walked + length(*at - (*route)[i])});
                break; // once per panel
            }
            walked += length((*route)[i + 1] - (*route)[i]);
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const PanelCrossing &a, const PanelCrossing &b) { return a.alongMm < b.alongMm; });
    return out;
}

std::vector<PanelCrossing> panelCrossings(const Harness &harness, const vehicle::Package &package)
{
    std::vector<PanelCrossing> out;
    for (const LayoutSegment &s : harness.layoutSegments) {
        for (const PanelCrossing &c : segmentCrossings(harness, s, package)) {
            if (!s.grommetPanels.contains(c.panelId))
                out.push_back(c);
        }
    }
    return out;
}

} // namespace tbh::calc
