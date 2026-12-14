// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/VehiclePackage.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace tbh::vehicle {

using namespace Qt::StringLiterals;

namespace {

class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::vehicle::VehiclePackage)
};

struct Failure
{
    QString message;
};

[[noreturn]] void fail(const QString &message)
{
    throw Failure{message};
}

QString str(const QJsonObject &o, const char *key, const QString &ctx, bool required = false)
{
    const QJsonValue v = o.value(QLatin1StringView(key));
    if (v.isUndefined() || v.isNull()) {
        if (required)
            fail(Tr::tr("%1: missing \"%2\".").arg(ctx, QLatin1StringView(key)));
        return {};
    }
    if (!v.isString())
        fail(Tr::tr("%1: \"%2\" must be text.").arg(ctx, QLatin1StringView(key)));
    return v.toString();
}

double num(const QJsonValue &v, const QString &ctx)
{
    if (!v.isDouble())
        fail(Tr::tr("%1 must be a number.").arg(ctx));
    return v.toDouble();
}

Vec3 vec(const QJsonValue &v, const QString &ctx)
{
    const QJsonArray a = v.toArray();
    if (!v.isArray() || a.size() != 3)
        fail(Tr::tr("%1 must be [x, y, z] in millimeters.").arg(ctx));
    return {num(a[0], ctx + u"[0]"_s), num(a[1], ctx + u"[1]"_s), num(a[2], ctx + u"[2]"_s)};
}

QJsonArray toJson(const Vec3 &v)
{
    return {v.x, v.y, v.z};
}

Status status(const QJsonObject &o, const QString &ctx)
{
    const QString s = str(o, "status", ctx);
    if (s.isEmpty() || s == u"verify"_s)
        return Status::Verify;
    if (s == u"confirmed"_s)
        return Status::Confirmed;
    fail(Tr::tr("%1: status \"%2\" is not \"verify\" or \"confirmed\".").arg(ctx, s));
}

QString statusText(Status s)
{
    return s == Status::Confirmed ? u"confirmed"_s : u"verify"_s;
}

QJsonArray list(const QJsonObject &o, const char *key, const QString &ctx)
{
    const QJsonValue v = o.value(QLatin1StringView(key));
    if (v.isUndefined())
        return {};
    if (!v.isArray())
        fail(Tr::tr("%1: \"%2\" must be a list.").arg(ctx, QLatin1StringView(key)));
    return v.toArray();
}

QJsonObject object(const QJsonValue &v, const QString &ctx)
{
    if (!v.isObject())
        fail(Tr::tr("%1 must be an object.").arg(ctx));
    return v.toObject();
}

template<typename T>
void uniqueIds(const std::vector<T> &items, const QString &what)
{
    QSet<QString> seen;
    for (const T &item : items) {
        if (item.id.isEmpty())
            fail(Tr::tr("A %1 has no id.").arg(what));
        if (seen.contains(item.id))
            fail(Tr::tr("Duplicate %1 id \"%2\".").arg(what, item.id));
        seen.insert(item.id);
    }
}

} // namespace

const RefPoint *Package::point(const QString &id) const
{
    const auto it = std::find_if(points.begin(), points.end(), [&](const RefPoint &p) { return p.id == id; });
    return it == points.end() ? nullptr : &*it;
}

const Source *Package::source(const QString &id) const
{
    const auto it = std::find_if(sources.begin(), sources.end(), [&](const Source &s) { return s.id == id; });
    return it == sources.end() ? nullptr : &*it;
}

QString Package::title() const
{
    QString years;
    if (yearFrom > 0)
        years = yearTo > yearFrom ? u"%1-%2"_s.arg(yearFrom).arg(yearTo % 100, 2, 10, QLatin1Char('0'))
                                  : QString::number(yearFrom);
    QStringList parts{years, make, model, bodyStyle};
    parts.removeAll(QString());
    const QString built = parts.join(u' ');
    return name.isEmpty() ? built : name;
}

std::pair<int, int> Package::statusCounts() const
{
    int verify = 0, confirmed = 0;
    auto count = [&](Status s) { ++(s == Status::Confirmed ? confirmed : verify); };
    for (const RefPoint &p : points)
        count(p.status);
    for (const Panel &p : panels)
        count(p.status);
    for (const Part &p : parts)
        count(p.status);
    for (const Loom &l : looms)
        count(l.status);
    for (const ConnectorSite &c : connectors)
        count(c.status);
    for (const Skin &s : skins)
        count(s.status);
    return {verify, confirmed};
}

std::pair<Vec3, Vec3> Package::bounds() const
{
    constexpr double big = std::numeric_limits<double>::max();
    Vec3 lo{big, big, big}, hi{-big, -big, -big};
    bool any = false;
    auto add = [&](const Vec3 &v) {
        any = true;
        lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
        hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
    };
    for (const RefPoint &p : points)
        add(p.mm);
    for (const Part &p : parts) {
        add({p.center.x - p.size.x / 2, p.center.y - p.size.y / 2, p.center.z - p.size.z / 2});
        add({p.center.x + p.size.x / 2, p.center.y + p.size.y / 2, p.center.z + p.size.z / 2});
    }
    for (const Loom &l : looms) {
        for (const Vec3 &v : l.path)
            add(v);
    }
    for (const ConnectorSite &c : connectors)
        add(c.at);
    for (const Skin &s : skins) {
        for (const Vec3 &v : s.vertices)
            add(v);
    }
    return any ? std::pair{lo, hi} : std::pair{Vec3{}, Vec3{}};
}

std::optional<Package> readPackage(const QByteArray &json, QString *error)
{
    try {
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject())
            fail(Tr::tr("The vehicle package is not valid JSON: %1").arg(parseError.errorString()));
        const QJsonObject o = doc.object();
        const QString root = u"package"_s;
        const int version = o.value(u"formatVersion").toInt(1);
        if (version > kPackageFormatVersion)
            fail(Tr::tr("The vehicle package is format %1; this version reads up to %2.")
                     .arg(version)
                     .arg(kPackageFormatVersion));
        Package p;
        p.id = str(o, "id", root, true);
        p.name = str(o, "name", root);
        p.make = str(o, "make", root);
        p.model = str(o, "model", root);
        p.bodyStyle = str(o, "bodyStyle", root);
        p.yearFrom = o.value(u"yearFrom").toInt();
        p.yearTo = o.value(u"yearTo").toInt(p.yearFrom);
        if (p.yearTo < p.yearFrom)
            fail(Tr::tr("%1: yearTo is before yearFrom.").arg(root));
        p.demo = o.value(u"demo").toBool(false);
        p.notes = str(o, "notes", root);

        const QJsonArray sources = list(o, "sources", root);
        for (qsizetype i = 0; i < sources.size(); ++i) {
            const QString ctx = u"sources[%1]"_s.arg(i);
            const QJsonObject s = object(sources[i], ctx);
            p.sources.push_back({str(s, "id", ctx, true), str(s, "title", ctx, true), str(s, "detail", ctx)});
        }
        uniqueIds(p.sources, Tr::tr("source"));
        auto checkSource = [&](const QString &id, const QString &ctx) {
            if (!id.isEmpty() && !p.source(id))
                fail(Tr::tr("%1 names source \"%2\", which is not in the list.").arg(ctx, id));
        };

        const QJsonArray points = list(o, "points", root);
        for (qsizetype i = 0; i < points.size(); ++i) {
            const QString ctx = u"points[%1]"_s.arg(i);
            const QJsonObject q = object(points[i], ctx);
            RefPoint r{str(q, "id", ctx, true), str(q, "name", ctx), vec(q.value(u"mm"), ctx + u".mm"_s),
                       status(q, ctx), str(q, "source", ctx), str(q, "note", ctx)};
            checkSource(r.source, ctx);
            p.points.push_back(r);
        }
        uniqueIds(p.points, Tr::tr("point"));

        const QJsonArray panels = list(o, "panels", root);
        for (qsizetype i = 0; i < panels.size(); ++i) {
            const QString ctx = u"panels[%1]"_s.arg(i);
            const QJsonObject q = object(panels[i], ctx);
            Panel panel{str(q, "id", ctx, true), str(q, "name", ctx), str(q, "group", ctx), {}, status(q, ctx),
                        str(q, "source", ctx)};
            const QJsonArray ids = list(q, "points", ctx);
            for (qsizetype j = 0; j < ids.size(); ++j) {
                if (!ids[j].isString() || !p.point(ids[j].toString()))
                    fail(Tr::tr("%1.points[%2] is not a point of the package.").arg(ctx).arg(j));
                panel.points << ids[j].toString();
            }
            if (panel.points.size() < 3)
                fail(Tr::tr("%1 needs 3 or more points.").arg(ctx));
            checkSource(panel.source, ctx);
            p.panels.push_back(panel);
        }
        uniqueIds(p.panels, Tr::tr("panel"));

        const QJsonArray parts = list(o, "parts", root);
        for (qsizetype i = 0; i < parts.size(); ++i) {
            const QString ctx = u"parts[%1]"_s.arg(i);
            const QJsonObject q = object(parts[i], ctx);
            Part part{str(q, "id", ctx, true), str(q, "name", ctx), str(q, "group", ctx),
                      vec(q.value(u"center"), ctx + u".center"_s), vec(q.value(u"size"), ctx + u".size"_s),
                      status(q, ctx), str(q, "source", ctx)};
            if (part.size.x <= 0 || part.size.y <= 0 || part.size.z <= 0)
                fail(Tr::tr("%1: every size must be positive.").arg(ctx));
            checkSource(part.source, ctx);
            p.parts.push_back(part);
        }
        uniqueIds(p.parts, Tr::tr("part"));

        const QJsonArray looms = list(o, "looms", root);
        for (qsizetype i = 0; i < looms.size(); ++i) {
            const QString ctx = u"looms[%1]"_s.arg(i);
            const QJsonObject q = object(looms[i], ctx);
            Loom loom{str(q, "id", ctx, true), str(q, "name", ctx), {}, status(q, ctx), str(q, "source", ctx)};
            const QJsonArray path = list(q, "path", ctx);
            for (qsizetype j = 0; j < path.size(); ++j)
                loom.path.push_back(vec(path[j], u"%1.path[%2]"_s.arg(ctx).arg(j)));
            if (loom.path.size() < 2)
                fail(Tr::tr("%1 needs 2 or more path points.").arg(ctx));
            checkSource(loom.source, ctx);
            p.looms.push_back(loom);
        }
        uniqueIds(p.looms, Tr::tr("loom"));

        const QJsonArray connectors = list(o, "connectors", root);
        for (qsizetype i = 0; i < connectors.size(); ++i) {
            const QString ctx = u"connectors[%1]"_s.arg(i);
            const QJsonObject q = object(connectors[i], ctx);
            ConnectorSite c{str(q, "id", ctx, true), str(q, "name", ctx), str(q, "type", ctx),
                            vec(q.value(u"at"), ctx + u".at"_s), status(q, ctx), str(q, "source", ctx)};
            checkSource(c.source, ctx);
            p.connectors.push_back(c);
        }
        uniqueIds(p.connectors, Tr::tr("connector site"));

        // Skins: flat lists, x y z per vertex and three vertex indexes per triangle, so a
        // few thousand triangles stay a compact file.
        const QJsonArray skins = list(o, "skins", root);
        for (qsizetype i = 0; i < skins.size(); ++i) {
            const QString ctx = u"skins[%1]"_s.arg(i);
            const QJsonObject q = object(skins[i], ctx);
            Skin skin{str(q, "id", ctx, true), str(q, "name", ctx), {}, {}, status(q, ctx), str(q, "source", ctx)};
            const QJsonArray v = list(q, "vertices", ctx);
            if (v.size() % 3 != 0)
                fail(Tr::tr("%1.vertices must hold x, y and z for each vertex.").arg(ctx));
            skin.vertices.reserve(size_t(v.size() / 3));
            for (qsizetype j = 0; j + 2 < v.size(); j += 3) {
                const QString at = u"%1.vertices[%2]"_s.arg(ctx).arg(j);
                skin.vertices.push_back({num(v[j], at), num(v[j + 1], at), num(v[j + 2], at)});
            }
            const QJsonArray t = list(q, "triangles", ctx);
            if (t.isEmpty() || t.size() % 3 != 0)
                fail(Tr::tr("%1.triangles must hold three vertex indexes for each of 1 or more triangles.").arg(ctx));
            const qsizetype count = qsizetype(skin.vertices.size());
            skin.triangles.reserve(size_t(t.size() / 3));
            for (qsizetype j = 0; j + 2 < t.size(); j += 3) {
                std::array<int, 3> tri{};
                for (int k = 0; k < 3; ++k) {
                    const QJsonValue n = t[j + k];
                    const double d = n.toDouble(-1);
                    if (!n.isDouble() || d != std::floor(d) || d < 0 || d >= double(count))
                        fail(Tr::tr("%1.triangles[%2] is not a vertex of the skin.").arg(ctx).arg(j + k));
                    tri[size_t(k)] = int(d);
                }
                skin.triangles.push_back(tri);
            }
            checkSource(skin.source, ctx);
            p.skins.push_back(std::move(skin));
        }
        uniqueIds(p.skins, Tr::tr("skin"));
        return p;
    } catch (const Failure &f) {
        if (error)
            *error = f.message;
        return std::nullopt;
    }
}

QByteArray writePackage(const Package &p)
{
    QJsonObject o{{u"formatVersion"_s, kPackageFormatVersion}, {u"id"_s, p.id}, {u"name"_s, p.name},
                  {u"make"_s, p.make}, {u"model"_s, p.model}, {u"bodyStyle"_s, p.bodyStyle},
                  {u"yearFrom"_s, p.yearFrom}, {u"yearTo"_s, p.yearTo}, {u"notes"_s, p.notes}};
    if (p.demo)
        o[u"demo"] = true;
    QJsonArray sources, points, panels, parts, looms, connectors, skins;
    for (const Source &s : p.sources)
        sources.append(QJsonObject{{u"id"_s, s.id}, {u"title"_s, s.title}, {u"detail"_s, s.detail}});
    auto common = [](QJsonObject &q, Status st, const QString &source) {
        q[u"status"] = statusText(st);
        if (!source.isEmpty())
            q[u"source"] = source;
    };
    for (const RefPoint &r : p.points) {
        QJsonObject q{{u"id"_s, r.id}, {u"name"_s, r.name}, {u"mm"_s, toJson(r.mm)}};
        if (!r.note.isEmpty())
            q[u"note"] = r.note;
        common(q, r.status, r.source);
        points.append(q);
    }
    for (const Panel &panel : p.panels) {
        QJsonObject q{{u"id"_s, panel.id}, {u"name"_s, panel.name}, {u"group"_s, panel.group},
                      {u"points"_s, QJsonArray::fromStringList(panel.points)}};
        common(q, panel.status, panel.source);
        panels.append(q);
    }
    for (const Part &part : p.parts) {
        QJsonObject q{{u"id"_s, part.id}, {u"name"_s, part.name}, {u"group"_s, part.group},
                      {u"center"_s, toJson(part.center)}, {u"size"_s, toJson(part.size)}};
        common(q, part.status, part.source);
        parts.append(q);
    }
    for (const Loom &l : p.looms) {
        QJsonArray path;
        for (const Vec3 &v : l.path)
            path.append(toJson(v));
        QJsonObject q{{u"id"_s, l.id}, {u"name"_s, l.name}, {u"path"_s, path}};
        common(q, l.status, l.source);
        looms.append(q);
    }
    for (const ConnectorSite &c : p.connectors) {
        QJsonObject q{{u"id"_s, c.id}, {u"name"_s, c.name}, {u"type"_s, c.type}, {u"at"_s, toJson(c.at)}};
        common(q, c.status, c.source);
        connectors.append(q);
    }
    for (const Skin &s : p.skins) {
        QJsonArray vertices, triangles;
        for (const Vec3 &v : s.vertices) {
            vertices.append(v.x);
            vertices.append(v.y);
            vertices.append(v.z);
        }
        for (const std::array<int, 3> &t : s.triangles) {
            for (int i : t)
                triangles.append(i);
        }
        QJsonObject q{{u"id"_s, s.id}, {u"name"_s, s.name}, {u"vertices"_s, vertices}, {u"triangles"_s, triangles}};
        common(q, s.status, s.source);
        skins.append(q);
    }
    o[u"sources"] = sources;
    o[u"points"] = points;
    o[u"panels"] = panels;
    o[u"parts"] = parts;
    o[u"looms"] = looms;
    o[u"connectors"] = connectors;
    if (!skins.isEmpty())
        o[u"skins"] = skins;
    return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

} // namespace tbh::vehicle
