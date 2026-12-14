// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/PanelRouter.h"

#include "calc/VehicleRoute.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <unordered_map>

namespace tbh::calc {

using vehicle::Vec3;

namespace {

Vec3 sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 add(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 mul(const Vec3 &a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3 &a, const Vec3 &b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double len(const Vec3 &a) { return std::sqrt(dot(a, a)); }
double dist(const Vec3 &a, const Vec3 &b) { return len(sub(a, b)); }
Vec3 unit(const Vec3 &a)
{
    const double l = len(a);
    return l > 1e-12 ? mul(a, 1 / l) : Vec3{};
}

constexpr double kInf = std::numeric_limits<double>::infinity();

// A panel face in its own plane: origin o, unit normal n, in-plane axes u and v.
struct Face
{
    QString id;
    std::vector<Vec3> poly;
    std::vector<std::pair<double, double>> poly2;
    double orient = 1; // +1 when poly2 runs counterclockwise
    Vec3 o, n, u, v;
    Vec3 lo, hi; // bounding box
};

std::vector<Face> facesOf(const vehicle::Package &package)
{
    std::vector<Face> out;
    for (const vehicle::Panel &panel : package.panels) {
        Face f;
        f.id = panel.id;
        for (const QString &id : panel.points) {
            if (const vehicle::RefPoint *p = package.point(id))
                f.poly.push_back(p->mm);
        }
        if (f.poly.size() < 3)
            continue;
        f.n = panelNormal(package, panel);
        if (len(f.n) == 0)
            continue;
        f.o = f.poly[0];
        f.u = unit(sub(f.poly[1], f.poly[0]));
        f.v = cross(f.n, f.u);
        double area = 0;
        for (const Vec3 &p : f.poly)
            f.poly2.emplace_back(dot(sub(p, f.o), f.u), dot(sub(p, f.o), f.v));
        for (size_t i = 0; i < f.poly2.size(); ++i) {
            const auto &a = f.poly2[i];
            const auto &b = f.poly2[(i + 1) % f.poly2.size()];
            area += a.first * b.second - b.first * a.second;
        }
        f.orient = area >= 0 ? 1 : -1;
        f.lo = f.hi = f.poly[0];
        for (const Vec3 &p : f.poly) {
            f.lo = {std::min(f.lo.x, p.x), std::min(f.lo.y, p.y), std::min(f.lo.z, p.z)};
            f.hi = {std::max(f.hi.x, p.x), std::max(f.hi.y, p.y), std::max(f.hi.z, p.z)};
        }
        out.push_back(f);
    }
    return out;
}

// Smallest signed distance from (x, y) to the face's edges: positive inside the polygon.
double edgeMargin(const Face &f, double x, double y)
{
    double m = kInf;
    for (size_t i = 0; i < f.poly2.size(); ++i) {
        const auto &a = f.poly2[i];
        const auto &b = f.poly2[(i + 1) % f.poly2.size()];
        const double ex = b.first - a.first, ey = b.second - a.second;
        const double el = std::hypot(ex, ey);
        if (el < 1e-9)
            continue;
        const double d = f.orient * (ex * (y - a.second) - ey * (x - a.first)) / el;
        m = std::min(m, d);
    }
    return m;
}

// Whether the run a-b goes through the face: it crosses its plane over the polygon (edges
// included, as runThroughPanel), more than `gapMm` from both ends.
bool crosses(const Face &f, const Vec3 &a, const Vec3 &b, double gapMm)
{
    const double da = dot(sub(a, f.o), f.n);
    const double db = dot(sub(b, f.o), f.n);
    if ((da > 0) == (db > 0) || da == db)
        return false;
    const double t = da / (da - db);
    const Vec3 at = add(a, mul(sub(b, a), t));
    if (dist(at, a) <= gapMm || dist(at, b) <= gapMm)
        return false;
    const Vec3 r = sub(at, f.o);
    return edgeMargin(f, dot(r, f.u), dot(r, f.v)) > -1e-6;
}

bool boxesApart(const Vec3 &alo, const Vec3 &ahi, const Vec3 &blo, const Vec3 &bhi, double margin)
{
    return ahi.x + margin < blo.x || alo.x - margin > bhi.x || ahi.y + margin < blo.y || alo.y - margin > bhi.y
           || ahi.z + margin < blo.z || alo.z - margin > bhi.z;
}

// Whether the run a-b passes through the box (shrunk by a millimeter, so a run that starts
// on a face, at a port, does not count).
bool hitsBox(const Box &box, const Vec3 &a, const Vec3 &b)
{
    double t0 = 0, t1 = 1;
    for (int k = 0; k < 3; ++k) {
        const double h = (k == 0 ? box.half.x : k == 1 ? box.half.y : box.half.z) - 1;
        if (h <= 0)
            return false;
        const double pa = dot(sub(a, box.center), box.axis[k]);
        const double pb = dot(sub(b, box.center), box.axis[k]);
        const double d = pb - pa;
        if (std::abs(d) < 1e-12) {
            if (std::abs(pa) > h)
                return false;
            continue;
        }
        double te = (-h - pa) / d, tx = (h - pa) / d;
        if (te > tx)
            std::swap(te, tx);
        t0 = std::max(t0, te);
        t1 = std::min(t1, tx);
        if (t0 > t1)
            return false;
    }
    return true;
}

bool insideBox(const Box &box, const Vec3 &p)
{
    for (int k = 0; k < 3; ++k) {
        const double h = (k == 0 ? box.half.x : k == 1 ? box.half.y : box.half.z) - 1;
        if (std::abs(dot(sub(p, box.center), box.axis[k])) >= h)
            return false;
    }
    return true;
}

// How far p is from lying against a face at the standoff (either side), over the face or
// within a standoff past its edges; infinity when over none.
double supportGap(const std::vector<Face> &faces, const Vec3 &p, double standoff, double pastEdge,
                  int *faceIndex = nullptr, double *side = nullptr)
{
    double best = kInf;
    for (size_t i = 0; i < faces.size(); ++i) {
        const Face &f = faces[i];
        if (boxesApart(p, p, f.lo, f.hi, standoff * 2 + 2))
            continue;
        const Vec3 r = sub(p, f.o);
        const double d = dot(r, f.n);
        const double gap = std::abs(std::abs(d) - standoff);
        if (gap >= best)
            continue;
        if (edgeMargin(f, dot(r, f.u), dot(r, f.v)) < -pastEdge)
            continue;
        best = gap;
        if (faceIndex)
            *faceIndex = int(i);
        if (side)
            *side = d >= 0 ? 1 : -1;
    }
    return best;
}

struct Sample
{
    Vec3 p;
    int face = -1;
    int side = 0; // +1 / -1: off that side of the face; 0: around one of its edges
};

class Router
{
public:
    Router(const vehicle::Package &package, const PanelRouteOptions &options)
        : m_faces(facesOf(package))
        , m_opt(options)
    {
        for (size_t i = 0; i < m_faces.size(); ++i)
            m_pass.push_back(options.passPanels.contains(m_faces[i].id));
        m_tol = std::max(2.0, m_opt.standoffMm * 0.5);
        m_cell = std::max(m_opt.gridMm * 1.5, m_opt.standoffMm * 3);
    }

    const std::vector<Face> &faces() const { return m_faces; }

    bool blocked(const Vec3 &a, const Vec3 &b) const
    {
        const Vec3 lo{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
        const Vec3 hi{std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
        for (size_t i = 0; i < m_faces.size(); ++i) {
            if (m_pass[i] || boxesApart(lo, hi, m_faces[i].lo, m_faces[i].hi, 1))
                continue;
            if (crosses(m_faces[i], a, b, 0.5))
                return true;
        }
        for (const Box &box : m_opt.obstacles) {
            if (hitsBox(box, a, b))
                return true;
        }
        return false;
    }

    bool supported(const Vec3 &p) const { return supportGap(m_faces, p, m_opt.standoffMm, m_tol) <= m_tol; }

    double freeAir(const Vec3 &a, const Vec3 &b) const
    {
        const double l = dist(a, b);
        if (l < 1e-9)
            return 0;
        const double step = std::clamp(m_opt.gridMm / 8, 2.0, 10.0);
        const int n = std::max(1, int(std::ceil(l / step)));
        double air = 0;
        for (int i = 0; i < n; ++i) {
            const Vec3 mid = add(a, mul(sub(b, a), (i + 0.5) / n));
            if (!supported(mid))
                air += l / n;
        }
        return air;
    }

    void buildSamples()
    {
        const double g = std::max(5.0, m_opt.gridMm);
        const double s = m_opt.standoffMm;
        for (size_t fi = 0; fi < m_faces.size(); ++fi) {
            const Face &f = m_faces[fi];
            std::vector<std::pair<double, double>> pts;
            double x0 = kInf, x1 = -kInf, y0 = kInf, y1 = -kInf;
            for (const auto &p : f.poly2) {
                x0 = std::min(x0, p.first);
                x1 = std::max(x1, p.first);
                y0 = std::min(y0, p.second);
                y1 = std::max(y1, p.second);
            }
            for (double x = x0 + s; x <= x1 - s + 1e-6; x += g) {
                for (double y = y0 + s; y <= y1 - s + 1e-6; y += g) {
                    if (edgeMargin(f, x, y) >= s - 1e-6)
                        pts.emplace_back(x, y);
                }
            }
            std::vector<std::pair<double, double>> wraps;
            for (size_t i = 0; i < f.poly2.size(); ++i) {
                const auto &a = f.poly2[i];
                const auto &b = f.poly2[(i + 1) % f.poly2.size()];
                const double ex = b.first - a.first, ey = b.second - a.second;
                const double el = std::hypot(ex, ey);
                if (el < 1e-9)
                    continue;
                // Inward normal (left of the edge on a counterclockwise polygon).
                const double nx = -ey / el * f.orient, ny = ex / el * f.orient;
                const int k = std::max(1, int(std::ceil(el / g)));
                for (int j = 0; j <= k; ++j) {
                    const double x = a.first + ex * j / k, y = a.second + ey * j / k;
                    const double ix = x + nx * s, iy = y + ny * s;
                    if (edgeMargin(f, ix, iy) >= s - 1e-6)
                        pts.emplace_back(ix, iy);
                    wraps.emplace_back(x - nx * s, y - ny * s);
                }
            }
            for (const auto &p : pts) {
                const Vec3 base = add(f.o, add(mul(f.u, p.first), mul(f.v, p.second)));
                addSample(Sample{add(base, mul(f.n, s)), int(fi), 1});
                addSample(Sample{sub(base, mul(f.n, s)), int(fi), -1});
            }
            for (const auto &p : wraps)
                addSample(Sample{add(f.o, add(mul(f.u, p.first), mul(f.v, p.second))), int(fi), 0});
        }
    }

    // Cheapest path from a to b through the samples (a and b included), or empty.
    std::vector<Vec3> leg(const Vec3 &a, const Vec3 &b) const
    {
        const size_t n = m_samples.size();
        const size_t A = n, B = n + 1;
        auto cost = [&](const Vec3 &p, const Vec3 &q) {
            return dist(p, q) + (m_opt.freeAirPenalty - 1) * freeAir(p, q);
        };
        const std::vector<std::pair<size_t, double>> fromA = endLinks(a, cost);
        const std::vector<std::pair<size_t, double>> toB = endLinks(b, cost);
        std::unordered_map<size_t, double> intoB;
        for (const auto &[i, c] : toB)
            intoB[i] = c;
        std::vector<double> best(n + 2, kInf);
        std::vector<size_t> prev(n + 2, size_t(-1));
        using Item = std::pair<double, size_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
        best[A] = 0;
        queue.push({0, A});
        if (!blocked(a, b)) {
            best[B] = dist(a, b) + (m_opt.freeAirPenalty - 1) * freeAir(a, b);
            prev[B] = A;
            queue.push({best[B], B});
        }
        for (const auto &[i, c] : fromA) {
            if (c < best[i]) {
                best[i] = c;
                prev[i] = A;
                queue.push({c, i});
            }
        }
        while (!queue.empty()) {
            const auto [d, i] = queue.top();
            queue.pop();
            if (d > best[i])
                continue;
            if (i == B)
                break;
            if (i == A)
                continue;
            if (auto it = intoB.find(i); it != intoB.end() && d + it->second < best[B]) {
                best[B] = d + it->second;
                prev[B] = i;
                queue.push({best[B], B});
            }
            const Sample &si = m_samples[i];
            forNear(si.p, std::max(m_opt.gridMm * 1.5, m_opt.standoffMm * 3), [&](size_t j) {
                if (j == i)
                    return;
                const Sample &sj = m_samples[j];
                const bool sameLayer = sj.face == si.face && sj.side == si.side && si.side != 0;
                const double l = dist(si.p, sj.p);
                if (sameLayer && l > m_opt.gridMm * 1.5)
                    return;
                const double c = sameLayer ? l : cost(si.p, sj.p);
                if (d + c >= best[j])
                    return;
                if (blocked(si.p, sj.p))
                    return;
                best[j] = d + c;
                prev[j] = i;
                queue.push({best[j], j});
            });
        }
        if (best[B] == kInf)
            return {};
        std::vector<Vec3> out;
        for (size_t i = B; i != size_t(-1); i = prev[i])
            out.push_back(i == A ? a : i == B ? b : m_samples[i].p);
        std::reverse(out.begin(), out.end());
        return out;
    }

    // Pulls the route taut; points flagged fixed stay.
    void tighten(std::vector<Vec3> &pts, std::vector<bool> &fixed) const
    {
        for (int round = 0; round < 40; ++round) {
            bool changed = false;
            // Take points out where the straighter run is clear and adds no free air.
            for (size_t i = 1; i + 1 < pts.size();) {
                if (!fixed[i] && !blocked(pts[i - 1], pts[i + 1])
                    && freeAir(pts[i - 1], pts[i + 1])
                           <= freeAir(pts[i - 1], pts[i]) + freeAir(pts[i], pts[i + 1]) + 0.5) {
                    pts.erase(pts.begin() + qsizetype(i));
                    fixed.erase(fixed.begin() + qsizetype(i));
                    changed = true;
                } else {
                    ++i;
                }
            }
            // Slide the corners that remain toward their neighbors, kept against their panels.
            double gained = 0;
            for (size_t i = 1; i + 1 < pts.size(); ++i) {
                if (fixed[i])
                    continue;
                const Vec3 &a = pts[i - 1], &c = pts[i + 1], p = pts[i];
                const double before = dist(a, p) + dist(p, c);
                const double airBefore = freeAir(a, p) + freeAir(p, c);
                const Vec3 mid = mul(add(a, c), 0.5);
                for (double alpha : {0.5, 0.25, 0.1}) {
                    const Vec3 q = settle(p, add(p, mul(sub(mid, p), alpha)));
                    const double after = dist(a, q) + dist(q, c);
                    if (after >= before - 0.05 || blocked(a, q) || blocked(q, c)
                        || freeAir(a, q) + freeAir(q, c) > airBefore + 0.5)
                        continue;
                    pts[i] = q;
                    gained += before - after;
                    break;
                }
            }
            if (!changed && gained < 0.5)
                break;
        }
    }

private:
    void addSample(const Sample &s)
    {
        for (const Box &box : m_opt.obstacles) {
            if (insideBox(box, s.p))
                return;
        }
        m_grid[key(s.p)].push_back(m_samples.size());
        m_samples.push_back(s);
    }

    int64_t cellOf(double v) const { return int64_t(std::floor(v / m_cell)); }
    int64_t key(const Vec3 &p) const { return keyOf(cellOf(p.x), cellOf(p.y), cellOf(p.z)); }
    static int64_t keyOf(int64_t x, int64_t y, int64_t z)
    {
        return ((x & 0x1FFFFF) << 42) | ((y & 0x1FFFFF) << 21) | (z & 0x1FFFFF);
    }

    template<typename F>
    void forNear(const Vec3 &p, double radius, F &&f) const
    {
        const int64_t r = int64_t(std::ceil(radius / m_cell));
        const int64_t cx = cellOf(p.x), cy = cellOf(p.y), cz = cellOf(p.z);
        for (int64_t x = cx - r; x <= cx + r; ++x) {
            for (int64_t y = cy - r; y <= cy + r; ++y) {
                for (int64_t z = cz - r; z <= cz + r; ++z) {
                    auto it = m_grid.find(keyOf(x, y, z));
                    if (it == m_grid.end())
                        continue;
                    for (size_t j : it->second) {
                        if (dist(m_samples[j].p, p) <= radius)
                            f(j);
                    }
                }
            }
        }
    }

    // Links from an end to the samples it can reach in a straight clear run: those within
    // reach, or the nearest dozen when none is.
    template<typename C>
    std::vector<std::pair<size_t, double>> endLinks(const Vec3 &e, C &&cost) const
    {
        std::vector<std::pair<size_t, double>> out;
        forNear(e, m_opt.reachMm, [&](size_t j) {
            if (!blocked(e, m_samples[j].p))
                out.push_back({j, cost(e, m_samples[j].p)});
        });
        if (!out.empty())
            return out;
        std::vector<std::pair<double, size_t>> all;
        for (size_t j = 0; j < m_samples.size(); ++j)
            all.push_back({dist(e, m_samples[j].p), j});
        std::sort(all.begin(), all.end());
        for (const auto &[d, j] : all) {
            if (out.size() >= 12)
                break;
            if (!blocked(e, m_samples[j].p))
                out.push_back({j, cost(e, m_samples[j].p)});
        }
        return out;
    }

    // Moves q onto the panel surfaces p lies against (held off by the standoff): onto their
    // planes in turn, so at a joint it lands on the joint's line. Unsupported p: q as is.
    Vec3 settle(const Vec3 &p, Vec3 q) const
    {
        std::vector<std::pair<int, double>> holds;
        for (size_t i = 0; i < m_faces.size(); ++i) {
            const Face &f = m_faces[i];
            const Vec3 r = sub(p, f.o);
            const double d = dot(r, f.n);
            if (std::abs(std::abs(d) - m_opt.standoffMm) > m_tol)
                continue;
            if (edgeMargin(f, dot(r, f.u), dot(r, f.v)) < -m_tol)
                continue;
            holds.push_back({int(i), d >= 0 ? 1.0 : -1.0});
        }
        for (int it = 0; it < 8 && !holds.empty(); ++it) {
            for (const auto &[i, side] : holds) {
                const Face &f = m_faces[size_t(i)];
                const double d = dot(sub(q, f.o), f.n) - side * m_opt.standoffMm;
                q = sub(q, mul(f.n, d));
            }
        }
        return q;
    }

    std::vector<Face> m_faces;
    std::vector<bool> m_pass;
    PanelRouteOptions m_opt;
    double m_tol = 5;
    double m_cell = 60;
    std::vector<Sample> m_samples;
    std::unordered_map<int64_t, std::vector<size_t>> m_grid;
};

} // namespace

PanelRoute routeAlongPanels(const vehicle::Package &package, const Vec3 &start, const Vec3 &end,
                            const std::vector<Vec3> &vias, const PanelRouteOptions &options)
{
    PanelRoute out;
    Router router(package, options);
    router.buildSamples();
    std::vector<Vec3> stops{start};
    stops.insert(stops.end(), vias.begin(), vias.end());
    stops.push_back(end);
    std::vector<Vec3> pts{start};
    std::vector<bool> fixed{true};
    for (size_t i = 0; i + 1 < stops.size(); ++i) {
        const std::vector<Vec3> leg = router.leg(stops[i], stops[i + 1]);
        if (leg.empty()) {
            out.problem = QStringLiteral("No way along the panels between stop %1 and stop %2 that does not go "
                                         "through a panel or a part.")
                              .arg(i + 1)
                              .arg(i + 2);
            return out;
        }
        for (size_t k = 1; k < leg.size(); ++k) {
            pts.push_back(leg[k]);
            fixed.push_back(k + 1 == leg.size());
        }
    }
    router.tighten(pts, fixed);
    out.points.assign(pts.begin() + 1, pts.end() - 1);
    out.lengthMm = polylineLengthMm(pts);
    for (size_t i = 0; i + 1 < pts.size(); ++i)
        out.freeAirMm += router.freeAir(pts[i], pts[i + 1]);
    out.ok = true;
    return out;
}

QString supportingPanel(const vehicle::Package &package, const Vec3 &p, double standoffMm, double toleranceMm)
{
    const std::vector<Face> faces = facesOf(package);
    int face = -1;
    const double gap = supportGap(faces, p, standoffMm, toleranceMm, &face);
    return gap <= toleranceMm && face >= 0 ? faces[size_t(face)].id : QString();
}

double freeAirLengthMm(const vehicle::Package &package, const std::vector<Vec3> &polyline, double standoffMm,
                       double toleranceMm)
{
    const std::vector<Face> faces = facesOf(package);
    double air = 0;
    for (size_t i = 0; i + 1 < polyline.size(); ++i) {
        const double l = dist(polyline[i], polyline[i + 1]);
        const int n = std::max(1, int(std::ceil(l / 5)));
        for (int k = 0; k < n; ++k) {
            const Vec3 mid = add(polyline[i], mul(sub(polyline[i + 1], polyline[i]), (k + 0.5) / n));
            if (supportGap(faces, mid, standoffMm, toleranceMm) > toleranceMm)
                air += l / n;
        }
    }
    return air;
}

std::vector<MountSpot> suggestMountSpots(const vehicle::Package &package, const std::vector<Vec3> &route,
                                         double maxSpacingMm, const std::vector<double> &existingAlongMm,
                                         double standoffMm)
{
    std::vector<MountSpot> out;
    if (route.size() < 2 || maxSpacingMm <= 0)
        return out;
    const std::vector<Face> faces = facesOf(package);
    const double tol = std::max(2.0, standoffMm * 0.5);
    const double total = polylineLengthMm(route);
    std::vector<double> supports{0, total};
    for (double a : existingAlongMm) {
        if (a > 0 && a < total)
            supports.push_back(a);
    }
    std::sort(supports.begin(), supports.end());
    for (size_t i = 0; i + 1 < supports.size(); ++i) {
        double from = supports[i];
        const double to = supports[i + 1];
        while (to - from > maxSpacingMm + 1e-6) {
            bool placed = false;
            for (double at = from + maxSpacingMm; at > from + maxSpacingMm * 0.3; at -= 5) {
                const Vec3 p = cutRoute(route, at).at;
                int face = -1;
                if (supportGap(faces, p, standoffMm, tol, &face) <= tol && face >= 0) {
                    out.push_back({p, at, faces[size_t(face)].id});
                    from = at;
                    placed = true;
                    break;
                }
            }
            if (!placed)
                break; // nothing to fix a mount to in this stretch
        }
    }
    return out;
}

std::vector<Box> routingObstacles(const Harness &harness, const vehicle::Package &package)
{
    std::vector<Box> out;
    for (const Component &c : harness.components) {
        if (const auto box = componentBox(c))
            out.push_back(*box);
    }
    for (const vehicle::Part &part : package.parts)
        out.push_back(partBox(part));
    return out;
}

} // namespace tbh::calc
