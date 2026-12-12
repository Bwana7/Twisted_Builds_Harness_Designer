// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A small software renderer for the vehicle view: no GPU, no graphics driver, the same
// result on every machine. Triangles with a depth buffer and head-light shading, a section
// plane that cuts everything away on its far side, see-through triangles (drawn after the
// solid ones, back to front), and lines and points with a screen width.

#include <QColor>
#include <QImage>
#include <QMatrix4x4>
#include <QVector3D>
#include <QVector4D>

#include <optional>
#include <vector>

namespace tbh::app {

class SoftRenderer
{
public:
    // Starts a frame: `viewProjection` maps world to clip space; `eye` is the camera position
    // (for the head light and the back-to-front order).
    void begin(const QSize &size, const QMatrix4x4 &viewProjection, const QVector3D &eye, const QColor &background);
    // Keeps only what lies where a*x + b*y + c*z + d <= 0 (the plane's back side); nullopt
    // for no cut. Applies to everything drawn after it in the frame.
    void setSection(const std::optional<QVector4D> &plane) { m_section = plane; }

    // A triangle. Alpha below 1 makes it see-through: drawn by finish(), after everything
    // solid, and it does not hide what is behind it.
    void triangle(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &color);
    // A convex polygon, as a fan of triangles.
    void polygon(const std::vector<QVector3D> &corners, const QColor &color);
    // An axis-aligned box.
    void box(const QVector3D &center, const QVector3D &size, const QColor &color);
    // A line `widthPx` wide on screen, drawn over surfaces it lies on.
    void line(const QVector3D &a, const QVector3D &b, const QColor &color, float widthPx);
    // A square dot `sizePx` across.
    void point(const QVector3D &p, const QColor &color, float sizePx);

    // Draws the see-through triangles and returns the frame.
    QImage finish();

    // Screen position of a world point (nullopt when behind the camera).
    std::optional<QPointF> project(const QVector3D &p) const;
    // Whether a world point is kept by the section plane.
    bool kept(const QVector3D &p) const;

private:
    struct ScreenVertex
    {
        float x, y, z; // pixels, pixels, depth -1..1
    };
    void rasterize(const ScreenVertex &a, const ScreenVertex &b, const ScreenVertex &c, QRgb color, float alpha,
                   bool writeDepth, float depthBias);
    // Clips a world polygon by the section plane, then to the screen; draws it.
    void drawPolygon(std::vector<QVector3D> poly, const QColor &color, bool deferredPass);

    QImage m_image;
    std::vector<float> m_depth;
    QMatrix4x4 m_viewProjection;
    QVector3D m_eye;
    std::optional<QVector4D> m_section;
    struct Deferred
    {
        std::vector<QVector3D> poly;
        QColor color;
        float distance;
        std::optional<QVector4D> section;
    };
    std::vector<Deferred> m_deferred;
};

} // namespace tbh::app
