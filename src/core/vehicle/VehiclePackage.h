// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A vehicle package: the factory body and wiring of one vehicle, as reference geometry for
// placing and routing a new harness. The package is read-only in the app: what the build
// adds lives in the harness file, so the factory body stays as documented.
//
// Coordinates are millimeters in the vehicle's own axes: x runs rearward from the
// package's front datum, y to the right (passenger side on a left-hand-drive car), z up.
// Every documented value carries its standing, as in the project's rules: Verify = taken
// from a document (named by `source`) and not yet checked on the car; Confirmed = measured
// on the car or given by the user.

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace tbh::vehicle {

struct Vec3
{
    double x = 0, y = 0, z = 0;
    bool operator==(const Vec3 &) const = default;
};

enum class Status { Verify, Confirmed };

struct Source
{
    QString id;
    QString title;  // e.g. "1965 Corvair Shop Manual"
    QString detail; // edition, section, page
    bool operator==(const Source &) const = default;
};

// A named point the body is built from, e.g. an underbody reference point.
struct RefPoint
{
    QString id;
    QString name;
    Vec3 mm;
    Status status = Status::Verify;
    QString source; // Source::id
    QString note;
    bool operator==(const RefPoint &) const = default;
};

// A body panel face: a planar, convex polygon through reference points (split a concave
// panel into several). Drawn as a surface; a harness crossing it needs a way through.
struct Panel
{
    QString id;
    QString name;  // e.g. "Firewall"
    QString group; // e.g. "Underbody", "Front compartment"
    QStringList points; // RefPoint ids, in order around the polygon (3 or more)
    Status status = Status::Verify;
    QString source;
    bool operator==(const Panel &) const = default;
};

// A factory component, drawn as a box: its center and size along the axes.
struct Part
{
    QString id;
    QString name;
    QString group;
    Vec3 center;
    Vec3 size;
    Status status = Status::Verify;
    QString source;
    bool operator==(const Part &) const = default;
};

// A factory harness run: the path its loom takes.
struct Loom
{
    QString id;
    QString name;
    std::vector<Vec3> path; // 2 or more points
    Status status = Status::Verify;
    QString source;
    bool operator==(const Loom &) const = default;
};

// Where a factory connection is made, and what kind of connector it is.
struct ConnectorSite
{
    QString id;
    QString name;
    QString type; // e.g. "Packard 56 bullet"
    Vec3 at;
    Status status = Status::Verify;
    QString source;
    bool operator==(const ConnectorSite &) const = default;
};

// The outside of the body as triangles, for its shape only: a layout can be judged against
// the car as it looks. Not a place to put things: clicks and grommet marks ignore it.
struct Skin
{
    QString id;
    QString name; // e.g. "Body exterior"
    std::vector<Vec3> vertices;
    std::vector<std::array<int, 3>> triangles; // indexes into vertices
    Status status = Status::Verify;
    QString source;
    bool operator==(const Skin &) const = default;
};

struct Package
{
    QString id; // stable, e.g. "chevrolet-corvair-1965-convertible"
    QString name;
    QString make;
    QString model;
    QString bodyStyle;
    int yearFrom = 0;
    int yearTo = 0;
    // Made-up geometry for trying the app. Never presented as a real vehicle.
    bool demo = false;
    QString notes;
    std::vector<Source> sources;
    std::vector<RefPoint> points;
    std::vector<Panel> panels;
    std::vector<Part> parts;
    std::vector<Loom> looms;
    std::vector<ConnectorSite> connectors;
    std::vector<Skin> skins;

    const RefPoint *point(const QString &id) const;
    const Source *source(const QString &id) const;
    // "1965", "1967-69" style years and the name, e.g. "1965 Chevrolet Corvair convertible".
    QString title() const;
    // Values marked Verify and Confirmed: points, panels, parts, looms, connector sites and skins.
    std::pair<int, int> statusCounts() const;
    // The box around every point, part, loom, connector site and skin vertex (min, max); both
    // zero if empty.
    std::pair<Vec3, Vec3> bounds() const;
    bool operator==(const Package &) const = default;
};

inline constexpr int kPackageFormatVersion = 1;

// Reads a package; nullopt with the reason (field path included) when the JSON is not one:
// ids must be unique per list and not empty, panels need 3 or more existing points, looms 2
// or more path points, skins 1 or more triangles over existing vertices, sources named must
// exist, and status is "verify" or "confirmed".
std::optional<Package> readPackage(const QByteArray &json, QString *error);
QByteArray writePackage(const Package &package);

} // namespace tbh::vehicle
