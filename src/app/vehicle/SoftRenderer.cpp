// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/SoftRenderer.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tbh::app {

namespace {

// Sutherland-Hodgman: the part of `poly` where f(p) <= 0, f linear.
template<typename P, typename F>
std::vector<P> clip(const std::vector<P> &poly, F f)
{
    std::vector<P> out;
    if (poly.empty())
        return out;
    for (size_t i = 0; i < poly.size(); ++i) {
        const P &a = poly[i];
        const P &b = poly[(i + 1) % poly.size()];
        const float fa = f(a), fb = f(b);
        if (fa <= 0)
            out.push_back(a);
        if ((fa <= 0) != (fb <= 0)) {
            const float t = fa / (fa - fb);
            out.push_back(a + (b - a) * t);
        }
    }
    return out;
}

} // namespace

void SoftRenderer::begin(const QSize &size, const QMatrix4x4 &viewProjection, const QVector3D &eye,
                         const QColor &background)
{
    if (m_image.size() != size)
        m_image = QImage(size, QImage::Format_ARGB32_Premultiplied);
    m_image.fill(background);
    m_depth.assign(size_t(std::max(0, size.width() * size.height())), std::numeric_limits<float>::max());
    m_viewProjection = viewProjection;
    m_eye = eye;
    m_section.reset();
    m_deferred.clear();
}

bool SoftRenderer::kept(const QVector3D &p) const
{
    return !m_section || QVector3D::dotProduct(m_section->toVector3D(), p) + m_section->w() <= 0;
}

std::optional<QPointF> SoftRenderer::project(const QVector3D &p) const
{
    const QVector4D c = m_viewProjection.map(QVector4D(p, 1));
    if (c.w() <= 1e-6f)
        return std::nullopt;
    return QPointF((c.x() / c.w() + 1) * 0.5 * m_image.width(), (1 - c.y() / c.w()) * 0.5 * m_image.height());
}

void SoftRenderer::triangle(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &color)
{
    polygon({a, b, c}, color);
}

void SoftRenderer::polygon(const std::vector<QVector3D> &corners, const QColor &color)
{
    if (corners.size() < 3)
        return;
    if (color.alphaF() < 0.999) {
        QVector3D centroid;
        for (const QVector3D &v : corners)
            centroid += v;
        centroid /= float(corners.size());
        m_deferred.push_back({corners, color, (centroid - m_eye).length(), m_section});
        return;
    }
    drawPolygon(corners, color, false);
}

void SoftRenderer::box(const QVector3D &center, const QVector3D &size, const QColor &color)
{
    const QVector3D h = size / 2;
    auto v = [&](float sx, float sy, float sz) { return center + QVector3D(sx * h.x(), sy * h.y(), sz * h.z()); };
    const std::vector<std::vector<QVector3D>> faces{
        {v(-1, -1, -1), v(1, -1, -1), v(1, 1, -1), v(-1, 1, -1)}, {v(-1, -1, 1), v(1, -1, 1), v(1, 1, 1), v(-1, 1, 1)},
        {v(-1, -1, -1), v(1, -1, -1), v(1, -1, 1), v(-1, -1, 1)}, {v(-1, 1, -1), v(1, 1, -1), v(1, 1, 1), v(-1, 1, 1)},
        {v(-1, -1, -1), v(-1, 1, -1), v(-1, 1, 1), v(-1, -1, 1)}, {v(1, -1, -1), v(1, 1, -1), v(1, 1, 1), v(1, -1, 1)}};
    for (const auto &f : faces)
        polygon(f, color);
}

void SoftRenderer::drawPolygon(std::vector<QVector3D> poly, const QColor &color, bool deferredPass)
{
    if (m_section) {
        const QVector3D n = m_section->toVector3D();
        const float d = m_section->w();
        poly = clip(poly, [&](const QVector3D &p) { return QVector3D::dotProduct(n, p) + d; });
        if (poly.size() < 3)
            return;
    }
    // Head light: faces toward the camera are bright, edge-on ones darker; both sides lit.
    QVector3D normal = QVector3D::crossProduct(poly[1] - poly[0], poly[2] - poly[0]);
    for (size_t i = 3; normal.lengthSquared() < 1e-12f && i < poly.size(); ++i)
        normal = QVector3D::crossProduct(poly[1] - poly[0], poly[i] - poly[0]);
    if (normal.lengthSquared() < 1e-12f)
        return;
    normal.normalize();
    QVector3D centroid;
    for (const QVector3D &v : poly)
        centroid += v;
    centroid /= float(poly.size());
    const float facing = std::abs(QVector3D::dotProduct(normal, (m_eye - centroid).normalized()));
    const float light = 0.45f + 0.55f * facing;
    const QRgb shaded = qRgb(std::clamp(int(color.red() * light), 0, 255), std::clamp(int(color.green() * light), 0, 255),
                             std::clamp(int(color.blue() * light), 0, 255));

    // To clip space; drop what is behind the near plane (z > -w kept).
    std::vector<QVector4D> clipPoly;
    clipPoly.reserve(poly.size());
    for (const QVector3D &v : poly)
        clipPoly.push_back(m_viewProjection.map(QVector4D(v, 1)));
    clipPoly = clip(clipPoly, [](const QVector4D &c) { return -(c.z() + c.w()); });
    if (clipPoly.size() < 3)
        return;
    std::vector<ScreenVertex> screen;
    for (const QVector4D &c : clipPoly) {
        const float w = std::max(c.w(), 1e-6f);
        screen.push_back({(c.x() / w + 1) * 0.5f * float(m_image.width()), (1 - c.y() / w) * 0.5f * float(m_image.height()),
                          c.z() / w});
    }
    for (size_t i = 1; i + 1 < screen.size(); ++i)
        rasterize(screen[0], screen[i], screen[i + 1], shaded, float(color.alphaF()), !deferredPass, 0);
}

void SoftRenderer::rasterize(const ScreenVertex &a, const ScreenVertex &b, const ScreenVertex &c, QRgb color,
                             float alpha, bool writeDepth, float depthBias)
{
    const int w = m_image.width(), h = m_image.height();
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 1e-6f)
        return;
    const int x0 = std::max(0, int(std::floor(std::min({a.x, b.x, c.x}))));
    const int x1 = std::min(w - 1, int(std::ceil(std::max({a.x, b.x, c.x}))));
    const int y0 = std::max(0, int(std::floor(std::min({a.y, b.y, c.y}))));
    const int y1 = std::min(h - 1, int(std::ceil(std::max({a.y, b.y, c.y}))));
    if (x0 > x1 || y0 > y1)
        return;
    const float inv = 1.0f / area;
    const int r = qRed(color), g = qGreen(color), bl = qBlue(color);
    for (int y = y0; y <= y1; ++y) {
        auto *row = reinterpret_cast<QRgb *>(m_image.scanLine(y));
        const float py = float(y) + 0.5f;
        for (int x = x0; x <= x1; ++x) {
            const float px = float(x) + 0.5f;
            const float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) * inv;
            const float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) * inv;
            const float w2 = 1 - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0)
                continue;
            const float z = w0 * a.z + w1 * b.z + w2 * c.z - depthBias;
            float &depth = m_depth[size_t(y) * size_t(w) + size_t(x)];
            if (z >= depth)
                continue;
            if (alpha >= 0.999f) {
                row[x] = color;
            } else {
                const QRgb under = row[x];
                row[x] = qRgb(int(r * alpha + qRed(under) * (1 - alpha)), int(g * alpha + qGreen(under) * (1 - alpha)),
                              int(bl * alpha + qBlue(under) * (1 - alpha)));
            }
            if (writeDepth)
                depth = z;
        }
    }
}

void SoftRenderer::line(const QVector3D &a0, const QVector3D &b0, const QColor &color, float widthPx)
{
    QVector3D a = a0, b = b0;
    if (m_section) { // keep the part on the plane's back side
        const QVector3D n = m_section->toVector3D();
        const float fa = QVector3D::dotProduct(n, a) + m_section->w();
        const float fb = QVector3D::dotProduct(n, b) + m_section->w();
        if (fa > 0 && fb > 0)
            return;
        if (fa > 0)
            a = a + (b - a) * (fa / (fa - fb));
        else if (fb > 0)
            b = b + (a - b) * (fb / (fb - fa));
    }
    QVector4D ca = m_viewProjection.map(QVector4D(a, 1)), cb = m_viewProjection.map(QVector4D(b, 1));
    const float fa = -(ca.z() + ca.w()), fb = -(cb.z() + cb.w());
    if (fa > 0 && fb > 0)
        return;
    if (fa > 0)
        ca = ca + (cb - ca) * (fa / (fa - fb));
    else if (fb > 0)
        cb = cb + (ca - cb) * (fb / (fb - fa));
    auto toScreen = [&](const QVector4D &c) {
        const float w = std::max(c.w(), 1e-6f);
        return ScreenVertex{(c.x() / w + 1) * 0.5f * float(m_image.width()),
                            (1 - c.y() / w) * 0.5f * float(m_image.height()), c.z() / w};
    };
    const ScreenVertex sa = toScreen(ca), sb = toScreen(cb);
    float dx = sb.x - sa.x, dy = sb.y - sa.y;
    const float len = std::hypot(dx, dy);
    if (len < 1e-3f) {
        point(a, color, widthPx);
        return;
    }
    const float half = widthPx / 2;
    const float nx = -dy / len * half, ny = dx / len * half;
    const ScreenVertex q0{sa.x + nx, sa.y + ny, sa.z}, q1{sa.x - nx, sa.y - ny, sa.z};
    const ScreenVertex q2{sb.x - nx, sb.y - ny, sb.z}, q3{sb.x + nx, sb.y + ny, sb.z};
    const QRgb rgb = color.rgb();
    rasterize(q0, q1, q2, rgb, 1, true, 2e-4f);
    rasterize(q0, q2, q3, rgb, 1, true, 2e-4f);
}

void SoftRenderer::point(const QVector3D &p, const QColor &color, float sizePx)
{
    if (!kept(p))
        return;
    const QVector4D c = m_viewProjection.map(QVector4D(p, 1));
    if (c.w() <= 1e-6f || c.z() < -c.w())
        return;
    const float x = (c.x() / c.w() + 1) * 0.5f * float(m_image.width());
    const float y = (1 - c.y() / c.w()) * 0.5f * float(m_image.height());
    const float z = c.z() / c.w();
    const float h = sizePx / 2;
    const ScreenVertex q0{x - h, y - h, z}, q1{x + h, y - h, z}, q2{x + h, y + h, z}, q3{x - h, y + h, z};
    rasterize(q0, q1, q2, color.rgb(), 1, true, 4e-4f);
    rasterize(q0, q2, q3, color.rgb(), 1, true, 4e-4f);
}

QImage SoftRenderer::finish()
{
    std::stable_sort(m_deferred.begin(), m_deferred.end(),
                     [](const Deferred &a, const Deferred &b) { return a.distance > b.distance; });
    const std::optional<QVector4D> section = m_section;
    for (const Deferred &d : m_deferred) {
        m_section = d.section;
        drawPolygon(d.poly, d.color, true);
    }
    m_section = section;
    m_deferred.clear();
    return m_image;
}

} // namespace tbh::app
