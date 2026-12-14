// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/HarnessJson.h"

#include "io/FileFormat.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>

#include <utility>

namespace tbh::io {

namespace {
// Translation context for this file (picked up by lupdate).
class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::io::HarnessJson)
};
} // namespace

using namespace Qt::StringLiterals;

namespace {

// Thrown inside this file only; converted to an error string at the API boundary.
struct FormatError
{
    QString message;
};

[[noreturn]] void fail(const QString &message)
{
    throw FormatError{message};
}

// ---- enum <-> string ------------------------------------------------------

template<typename E>
struct EnumName
{
    E value;
    const char *name;
};

constexpr EnumName<AccessoryKind> kAccessoryKinds[] = {{AccessoryKind::Label, "label"},
                                                       {AccessoryKind::Tie, "tie"},
                                                       {AccessoryKind::Mount, "mount"},
                                                       {AccessoryKind::Pin, "pin"}};
constexpr EnumName<PinPartKind> kPinPartKinds[] = {{PinPartKind::Terminal, "terminal"},
                                                   {PinPartKind::Seal, "seal"},
                                                   {PinPartKind::Plug, "plug"}};
constexpr EnumName<Gender> kGenders[] = {
    {Gender::None, "none"}, {Gender::Male, "male"}, {Gender::Female, "female"}};
constexpr EnumName<GaugeSystem> kGaugeSystems[] = {
    {GaugeSystem::Awg, "awg"}, {GaugeSystem::Mm2, "mm2"}};
constexpr EnumName<FreeEndKind> kFreeEndKinds[] = {{FreeEndKind::FlyingLead, "flyingLead"},
                                                   {FreeEndKind::Eyelet, "eyelet"},
                                                   {FreeEndKind::RingTerminal, "ringTerminal"},
                                                   {FreeEndKind::Bare, "bare"},
                                                   {FreeEndKind::Cut, "cut"}};
constexpr EnumName<EndType> kEndTypes[] = {{EndType::Pin, "pin"},
                                           {EndType::Splice, "splice"},
                                           {EndType::FlyingLead, "flyingLead"},
                                           {EndType::Eyelet, "eyelet"},
                                           {EndType::RingTerminal, "ringTerminal"},
                                           {EndType::Bare, "bare"}};
constexpr EnumName<SchematicSymbol> kSchematicSymbols[] = {{SchematicSymbol::None, "none"},
                                                           {SchematicSymbol::Ground, "ground"},
                                                           {SchematicSymbol::ChassisGround, "chassisGround"},
                                                           {SchematicSymbol::Power, "power"}};
constexpr EnumName<CableSource> kCableSources[] = {{CableSource::Built, "built"}, {CableSource::Bought, "bought"}};
constexpr EnumName<WireLead> kWireLeads[] = {
    {WireLead::Auto, "auto"}, {WireLead::Left, "left"}, {WireLead::Right, "right"}};
constexpr EnumName<LayoutNodeType> kLayoutNodeTypes[] = {{LayoutNodeType::Connector, "connector"},
                                                         {LayoutNodeType::Branch, "branch"},
                                                         {LayoutNodeType::Splice, "splice"},
                                                         {LayoutNodeType::FlyingLead, "flyingLead"},
                                                         {LayoutNodeType::Eyelet, "eyelet"}};
constexpr EnumName<SleevingCoverage> kSleevingCoverages[] = {{SleevingCoverage::Full, "full"}};
constexpr EnumName<ComponentFace> kComponentFaces[] = {{ComponentFace::End, "end"},
                                                       {ComponentFace::OtherEnd, "otherEnd"},
                                                       {ComponentFace::Side, "side"},
                                                       {ComponentFace::Top, "top"},
                                                       {ComponentFace::OtherSide, "otherSide"},
                                                       {ComponentFace::Bottom, "bottom"}};
constexpr EnumName<PortKind> kPortKinds[] = {{PortKind::Connector, "connector"},
                                             {PortKind::Vacuum, "vacuum"},
                                             {PortKind::Service, "service"},
                                             {PortKind::Other, "other"}};
constexpr EnumName<SleevingKind> kSleevingKinds[] = {{SleevingKind::Braided, "braided"},
                                                     {SleevingKind::SplitLoom, "splitLoom"},
                                                     {SleevingKind::HeatShrink, "heatShrink"},
                                                     {SleevingKind::Other, "other"}};

template<typename E, size_t N>
QString enumToString(const EnumName<E> (&table)[N], E value)
{
    for (const auto &entry : table) {
        if (entry.value == value)
            return QString::fromLatin1(entry.name);
    }
    Q_UNREACHABLE_RETURN(QString());
}

template<typename E, size_t N>
std::optional<E> enumFromString(const EnumName<E> (&table)[N], const QString &text)
{
    for (const auto &entry : table) {
        if (text == QLatin1StringView(entry.name))
            return entry.value;
    }
    return std::nullopt;
}

// ---- reading --------------------------------------------------------------

// Reads typed fields from one JSON object, tracking which keys were consumed so the
// rest can be preserved in `extra`. Absent keys yield defaults; wrong types fail.
class ObjectReader
{
public:
    ObjectReader(QJsonObject object, QString context)
        : m_object(std::move(object))
        , m_context(std::move(context))
    {
    }

    const QString &context() const { return m_context; }

    QString string(const char *key, bool required = false)
    {
        const QJsonValue value = take(key, required);
        if (value.isUndefined())
            return {};
        if (!value.isString())
            failType(key, "string");
        return value.toString();
    }

    QString id(const char *key = "id")
    {
        const QString value = string(key, true);
        if (value.isEmpty())
            fail(Tr::tr("%1: \"%2\" must not be empty.").arg(m_context, QLatin1StringView(key)));
        return value;
    }

    double number(const char *key, double defaultValue, bool required = false)
    {
        const QJsonValue value = take(key, required);
        if (value.isUndefined())
            return defaultValue;
        if (!value.isDouble())
            failType(key, "number");
        return value.toDouble();
    }

    std::optional<double> optionalNumber(const char *key)
    {
        const QJsonValue value = take(key, false);
        if (value.isUndefined() || value.isNull())
            return std::nullopt;
        if (!value.isDouble())
            failType(key, "number");
        return value.toDouble();
    }

    bool boolean(const char *key, bool defaultValue)
    {
        const QJsonValue value = take(key, false);
        if (value.isUndefined())
            return defaultValue;
        if (!value.isBool())
            failType(key, "boolean");
        return value.toBool();
    }

    QJsonArray array(const char *key)
    {
        const QJsonValue value = take(key, false);
        if (value.isUndefined())
            return {};
        if (!value.isArray())
            failType(key, "array");
        return value.toArray();
    }

    QJsonObject object(const char *key, bool required = false)
    {
        const QJsonValue value = take(key, required);
        if (value.isUndefined())
            return {};
        if (!value.isObject())
            failType(key, "object");
        return value.toObject();
    }

    template<typename E, size_t N>
    E enumValue(const char *key, const EnumName<E> (&table)[N], E defaultValue)
    {
        const QJsonValue value = take(key, false);
        if (value.isUndefined())
            return defaultValue;
        if (!value.isString())
            failType(key, "string");
        const auto parsed = enumFromString(table, value.toString());
        if (!parsed)
            fail(Tr::tr("%1: unknown value \"%2\" for \"%3\".")
                     .arg(m_context, value.toString(), QLatin1StringView(key)));
        return *parsed;
    }

    QJsonObject extra() const
    {
        QJsonObject rest = m_object;
        for (const QString &key : m_used)
            rest.remove(key);
        return rest;
    }

private:
    QJsonValue take(const char *key, bool required)
    {
        const QString name = QString::fromLatin1(key);
        m_used.insert(name);
        const QJsonValue value = m_object.value(name);
        if (required && value.isUndefined())
            fail(Tr::tr("%1: missing required field \"%2\".").arg(m_context, name));
        return value;
    }

    [[noreturn]] void failType(const char *key, const char *type) const
    {
        fail(Tr::tr("%1: field \"%2\" must be a %3.")
                 .arg(m_context, QLatin1StringView(key), QLatin1StringView(type)));
    }

    QJsonObject m_object;
    QString m_context;
    QSet<QString> m_used;
};

QJsonObject requireObject(const QJsonValue &value, const QString &context)
{
    if (!value.isObject())
        fail(Tr::tr("%1 must be an object.").arg(context));
    return value.toObject();
}

QString indexed(const QString &base, qsizetype index)
{
    return QStringLiteral("%1[%2]").arg(base).arg(index);
}

QJsonDocument parseEntry(const ZipEntries &entries, QLatin1StringView name, bool required)
{
    const auto it = entries.find(QString(name));
    if (it == entries.end()) {
        if (required)
            fail(Tr::tr("The container is missing \"%1\".").arg(name));
        return {};
    }
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(it->second, &parseError);
    if (parseError.error != QJsonParseError::NoError)
        fail(Tr::tr("\"%1\" is not valid JSON: %2 (offset %3).")
                 .arg(name, parseError.errorString())
                 .arg(parseError.offset));
    return doc;
}

QJsonArray entryArray(const ZipEntries &entries, QLatin1StringView name)
{
    const QJsonDocument doc = parseEntry(entries, name, false);
    if (doc.isNull())
        return {};
    if (!doc.isArray())
        fail(Tr::tr("\"%1\" must contain a JSON array.").arg(name));
    return doc.array();
}

Pin readPin(ObjectReader r)
{
    Pin pin;
    pin.id = r.id();
    pin.label = r.string("label");
    pin.circuitText = r.string("circuitText");
    pin.terminalPartNumber = r.string("terminalPartNumber");
    pin.sealPartNumber = r.string("sealPartNumber");
    pin.isCavityPlug = r.boolean("isCavityPlug", false);
    pin.plugPartNumber = r.string("plugPartNumber");
    pin.notes = r.string("notes");
    pin.extra = r.extra();
    return pin;
}

Connector readConnector(ObjectReader r)
{
    Connector c;
    c.id = r.id();
    c.label = r.string("label");
    c.partNumber = r.string("partNumber");
    c.manufacturer = r.string("manufacturer");
    c.description = r.string("description");
    c.gender = r.enumValue("gender", kGenders, Gender::None);
    c.notes = r.string("notes");
    c.backshellPartNumber = r.string("backshellPartNumber");
    c.strainReliefPartNumber = r.string("strainReliefPartNumber");
    c.factory = r.boolean("factory", false);
    c.moduleId = r.string("module");
    c.mateId = r.string("mateId");
    c.panel = r.string("panel");
    const QJsonArray pins = r.array("pins");
    const QString pinsContext = r.context() + QStringLiteral(".pins");
    for (qsizetype i = 0; i < pins.size(); ++i) {
        const QString context = indexed(pinsContext, i);
        c.pins.push_back(readPin(ObjectReader(requireObject(pins[i], context), context)));
    }
    c.extra = r.extra();
    return c;
}

WireEnd readWireEnd(ObjectReader r)
{
    const QString type = r.string("type", true);
    if (type == QLatin1StringView("pin"))
        return PinRef{r.id("connectorId"), r.id("pinId")};
    if (type == QLatin1StringView("splice"))
        return SpliceRef{r.id("spliceId")};
    if (type == QLatin1StringView("free"))
        return FreeEndRef{r.id("freeEndId")};
    fail(Tr::tr("%1: unknown wire end type \"%2\".").arg(r.context(), type));
}

Wire readWire(ObjectReader r)
{
    Wire w;
    w.id = r.id();
    w.name = r.string("name");
    w.circuitId = r.string("circuitId");
    const QString base = r.context();
    w.endA = readWireEnd(ObjectReader(r.object("endA", true), base + QStringLiteral(".endA")));
    w.endB = readWireEnd(ObjectReader(r.object("endB", true), base + QStringLiteral(".endB")));
    w.baseColor = r.string("baseColor");
    w.stripeColor = r.string("stripeColor");
    ObjectReader gauge(r.object("gauge"), base + QStringLiteral(".gauge"));
    w.gauge.value = gauge.number("value", 0.0);
    w.gauge.system = gauge.enumValue("system", kGaugeSystems, GaugeSystem::Awg);
    w.wireTypeId = r.string("wireTypeId");
    r.string("conductorKind"); // schema 1-3 wrote "single"; no longer used
    w.lengthOverrideMm = r.optionalNumber("lengthOverrideMm");
    w.factory = r.boolean("factory", false);
    w.leadA = r.enumValue("leadA", kWireLeads, WireLead::Auto);
    w.leadB = r.enumValue("leadB", kWireLeads, WireLead::Auto);
    w.currentA = r.optionalNumber("currentA");
    w.currentSource = r.string("currentSource");
    const QJsonArray route = r.array("routeSegmentIds");
    for (qsizetype i = 0; i < route.size(); ++i) {
        if (!route[i].isString())
            fail(Tr::tr("%1 must be a string.").arg(indexed(base + QStringLiteral(".routeSegmentIds"), i)));
        w.routeSegmentIds.push_back(route[i].toString());
    }
    w.extra = r.extra();
    return w;
}

Cable readCable(ObjectReader r)
{
    Cable c;
    c.id = r.id();
    c.label = r.string("label");
    const QString base = r.context();
    const QJsonArray wires = r.array("wireIds");
    for (qsizetype i = 0; i < wires.size(); ++i) {
        if (!wires[i].isString())
            fail(Tr::tr("%1 must be a string.").arg(indexed(base + QStringLiteral(".wireIds"), i)));
        c.wireIds.push_back(wires[i].toString());
    }
    c.twisted = r.boolean("twisted", true);
    c.layLengthMm = r.optionalNumber("layLengthMm");
    c.shieldWireId = r.string("shieldWireId");
    c.source = r.enumValue("source", kCableSources, CableSource::Built);
    c.partNumber = r.string("partNumber");
    c.jacketOdMm = r.optionalNumber("jacketOdMm");
    c.shieldPartNumber = r.string("shieldPartNumber");
    c.notes = r.string("notes");
    c.extra = r.extra();
    return c;
}

Splice readSplice(ObjectReader r)
{
    Splice s;
    s.id = r.id();
    s.label = r.string("label");
    s.partNumber = r.string("partNumber");
    s.symbol = r.enumValue("symbol", kSchematicSymbols, SchematicSymbol::None);
    s.moduleId = r.string("module");
    s.extra = r.extra();
    return s;
}

FreeEnd readFreeEnd(ObjectReader r)
{
    FreeEnd f;
    f.id = r.id();
    f.kind = r.enumValue("kind", kFreeEndKinds, FreeEndKind::FlyingLead);
    f.label = r.string("label");
    f.terminalPartNumber = r.string("terminalPartNumber");
    f.symbol = r.enumValue("symbol", kSchematicSymbols, SchematicSymbol::None);
    f.pairedCutId = r.string("pairedCutId");
    f.moduleId = r.string("module");
    f.extra = r.extra();
    return f;
}

vehicle::Vec3 readVec3(const QJsonArray &a, const QString &context)
{
    if (a.size() != 3 || !a[0].isDouble() || !a[1].isDouble() || !a[2].isDouble())
        fail(Tr::tr("%1 must be [x, y, z] in millimeters.").arg(context));
    return {a[0].toDouble(), a[1].toDouble(), a[2].toDouble()};
}

QJsonArray writeVec3(const vehicle::Vec3 &v)
{
    return {v.x, v.y, v.z};
}

LayoutNode readLayoutNode(ObjectReader r)
{
    LayoutNode n;
    n.id = r.id();
    n.type = r.enumValue("type", kLayoutNodeTypes, LayoutNodeType::Branch);
    n.refId = r.string("refId");
    // Files from before v0.1.1 name the list sharedSpliceIds.
    for (const char *key : {"sharedRefIds", "sharedSpliceIds"}) {
        const QJsonArray shared = r.array(key);
        for (qsizetype i = 0; i < shared.size(); ++i) {
            if (!shared[i].isString())
                fail(Tr::tr("%1 must be a string.")
                         .arg(indexed(r.context() + QLatin1Char('.') + QLatin1StringView(key), i)));
            n.sharedRefIds.push_back(shared[i].toString());
        }
    }
    ObjectReader pos(r.object("position"), r.context() + QStringLiteral(".position"));
    n.position = QPointF(pos.number("x", 0.0), pos.number("y", 0.0));
    if (const QJsonArray v = r.array("vehicle"); !v.isEmpty())
        n.vehiclePos = readVec3(v, r.context() + QStringLiteral(".vehicle"));
    n.autoPlaced = r.boolean("autoPlaced", false);
    n.vehicleEstimated = r.boolean("vehicleEstimated", false);
    n.extra = r.extra();
    return n;
}

LayoutSegment readLayoutSegment(ObjectReader r)
{
    LayoutSegment s;
    s.id = r.id();
    s.nodeA = r.id("nodeA");
    s.nodeB = r.id("nodeB");
    s.lengthMm = r.number("lengthMm", 0.0);
    s.lengthLocked = r.boolean("lengthLocked", false);
    s.routeAuto = r.boolean("routeAuto", false);
    s.label = r.string("label");
    s.sleevingId = r.string("sleevingId");
    s.sleevingCoverage = r.enumValue("sleevingCoverage", kSleevingCoverages, SleevingCoverage::Full);
    s.addOnSleeving = r.boolean("addOnSleeving", false);
    if (const QJsonObject bend = r.object("bend"); !bend.isEmpty()) {
        ObjectReader b(bend, r.context() + QStringLiteral(".bend"));
        s.bend = QPointF(b.number("x", 0.0, true), b.number("y", 0.0, true));
    }
    const QJsonArray path = r.array("vehiclePath");
    for (qsizetype i = 0; i < path.size(); ++i)
        s.vehiclePath.push_back(readVec3(path[i].toArray(), indexed(r.context() + QStringLiteral(".vehiclePath"), i)));
    const QJsonArray grommets = r.array("grommetPanels");
    for (qsizetype i = 0; i < grommets.size(); ++i) {
        if (!grommets[i].isString())
            fail(Tr::tr("%1 must be a string.").arg(indexed(r.context() + QStringLiteral(".grommetPanels"), i)));
        s.grommetPanels << grommets[i].toString();
    }
    s.extra = r.extra();
    return s;
}

std::vector<ComponentPort> readPorts(ObjectReader &r)
{
    std::vector<ComponentPort> ports;
    const QJsonArray array = r.array("ports");
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString context = indexed(r.context() + QStringLiteral(".ports"), i);
        ObjectReader pr(requireObject(array[i], context), context);
        ComponentPort p;
        p.id = pr.id();
        p.name = pr.string("name");
        p.kind = pr.enumValue("kind", kPortKinds, PortKind::Connector);
        p.partNumber = pr.string("partNumber");
        if (const QString face = pr.string("face"); !face.isEmpty()) {
            const auto it = std::find_if(std::begin(kComponentFaces), std::end(kComponentFaces),
                                         [&](const auto &e) { return QLatin1StringView(e.name) == face; });
            if (it == std::end(kComponentFaces))
                fail(Tr::tr("%1: unknown face \"%2\".").arg(context, face));
            p.face = it->value;
        }
        p.acrossMm = pr.optionalNumber("acrossMm");
        p.upMm = pr.optionalNumber("upMm");
        p.positionConfirmed = pr.boolean("positionConfirmed", false);
        p.connectorId = pr.string("connectorId");
        p.notes = pr.string("notes");
        p.extra = pr.extra();
        if (std::any_of(ports.begin(), ports.end(), [&](const ComponentPort &x) { return x.id == p.id; }))
            fail(Tr::tr("%1: port id \"%2\" is used twice.").arg(context, p.id));
        ports.push_back(p);
    }
    return ports;
}

Component readComponent(ObjectReader r)
{
    Component c;
    c.id = r.id();
    c.name = r.string("name");
    c.partNumber = r.string("partNumber");
    c.manufacturer = r.string("manufacturer");
    if (const QJsonArray size = r.array("size"); !size.isEmpty())
        c.sizeMm = readVec3(size, r.context() + QStringLiteral(".size"));
    c.flangeLengthMm = r.optionalNumber("flangeLengthMm");
    c.sizeSource = r.string("sizeSource");
    c.sizeConfirmed = r.boolean("sizeConfirmed", false);
    c.ports = readPorts(r);
    // Files from before ports: a list of connectors, all on one face.
    const QJsonArray connectors = r.array("connectorIds");
    const ComponentFace face = r.enumValue("connectorFace", kComponentFaces, ComponentFace::End);
    for (qsizetype i = 0; i < connectors.size(); ++i) {
        if (!connectors[i].isString())
            fail(Tr::tr("%1 must be a string.").arg(indexed(r.context() + QStringLiteral(".connectorIds"), i)));
        ComponentPort p;
        p.id = QStringLiteral("port%1").arg(c.ports.size() + 1);
        p.name = Tr::tr("Connector %1").arg(i + 1);
        p.face = face;
        p.connectorId = connectors[i].toString();
        c.ports.push_back(p);
    }
    c.mountingNotes = r.string("mountingNotes");
    if (const QJsonArray v = r.array("vehicle"); !v.isEmpty())
        c.vehiclePos = readVec3(v, r.context() + QStringLiteral(".vehicle"));
    if (const QJsonArray up = r.array("up"); !up.isEmpty())
        c.up = readVec3(up, r.context() + QStringLiteral(".up"));
    c.turnDeg = r.number("turnDeg", 0.0);
    c.notes = r.string("notes");
    c.vehicleEstimated = r.boolean("vehicleEstimated", false);
    c.extra = r.extra();
    return c;
}

LayoutAccessory readAccessory(ObjectReader r)
{
    LayoutAccessory a;
    a.id = r.id();
    a.kind = r.enumValue("kind", kAccessoryKinds, AccessoryKind::Label);
    a.segmentId = r.id("segmentId");
    a.offsetMm = r.number("offsetMm", 0.0);
    a.text = r.string("text");
    a.partNumber = r.string("partNumber");
    a.coverSleevingId = r.string("coverSleevingId");
    a.coverLengthMm = r.number("coverLengthMm", 0.0);
    a.notes = r.string("notes");
    if (const QJsonArray v = r.array("vehicle"); !v.isEmpty())
        a.vehiclePos = readVec3(v, r.context() + QStringLiteral(".vehicle"));
    a.panelId = r.string("panel");
    a.extra = r.extra();
    return a;
}

Note readNote(ObjectReader r, NoteCanvas canvas)
{
    Note n;
    n.id = r.id();
    n.canvas = canvas;
    n.text = r.string("text");
    ObjectReader pos(r.object("position"), r.context() + QStringLiteral(".position"));
    n.position = QPointF(pos.number("x", 0.0), pos.number("y", 0.0));
    if (canvas == NoteCanvas::Schematic) {
        n.sheetId = r.string("sheet");
        if (const QJsonObject frame = r.object("frame"); !frame.isEmpty()) {
            ObjectReader f(frame, r.context() + QStringLiteral(".frame"));
            const QSizeF size(f.number("width", 0.0, true), f.number("height", 0.0, true));
            if (!(size.width() > 0 && size.height() > 0))
                fail(Tr::tr("%1: an outline must be wider and taller than zero.").arg(f.context()));
            n.frameSize = size;
        }
    }
    n.extra = r.extra();
    return n;
}

Settings readSettings(ObjectReader r)
{
    Settings s;
    s.packingFactor = r.number("packingFactor", s.packingFactor);
    s.serviceLoopPercent = r.number("serviceLoopPercent", s.serviceLoopPercent);
    const QJsonObject strip = r.object("stripAllowanceMm");
    for (auto it = strip.begin(); it != strip.end(); ++it) {
        const auto type = enumFromString(kEndTypes, it.key());
        if (!type)
            fail(Tr::tr("settings.stripAllowanceMm: unknown end type \"%1\".").arg(it.key()));
        if (!it.value().isDouble())
            fail(Tr::tr("settings.stripAllowanceMm.%1 must be a number.").arg(it.key()));
        s.stripAllowanceMm[*type] = it.value().toDouble();
    }
    s.wasteFactorWirePercent = r.number("wasteFactorWirePercent", s.wasteFactorWirePercent);
    s.wasteFactorSleevingPercent = r.number("wasteFactorSleevingPercent", s.wasteFactorSleevingPercent);
    s.lengthRoundingIncrementMm = r.number("lengthRoundingIncrementMm", s.lengthRoundingIncrementMm);
    s.sleevingDiameterMarginPercent =
        r.number("sleevingDiameterMarginPercent", s.sleevingDiameterMarginPercent);
    s.twistTakeUpPercent = r.number("twistTakeUpPercent", s.twistTakeUpPercent);
    s.maxUntwistedMm = r.optionalNumber("maxUntwistedMm");
    if (s.maxUntwistedMm && *s.maxUntwistedMm <= 0)
        fail(Tr::tr("settings.maxUntwistedMm must be greater than 0."));
    s.maxSupportSpacingMm = r.optionalNumber("maxSupportSpacingMm");
    if (s.maxSupportSpacingMm && *s.maxSupportSpacingMm <= 0)
        fail(Tr::tr("settings.maxSupportSpacingMm must be greater than 0."));
    s.extra = r.extra();
    return s;
}

template<typename T, typename ReadFn>
std::vector<T> readArray(const QJsonArray &array, const QString &base, ReadFn read)
{
    std::vector<T> items;
    items.reserve(size_t(array.size()));
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString context = indexed(base, i);
        items.push_back(read(ObjectReader(requireObject(array[i], context), context)));
    }
    return items;
}

// ---- integrity ------------------------------------------------------------

template<typename T>
QSet<QString> uniqueIds(const std::vector<T> &items, const QString &what)
{
    QSet<QString> ids;
    for (const T &item : items) {
        if (ids.contains(item.id))
            fail(Tr::tr("Duplicate %1 id \"%2\".").arg(what, item.id));
        ids.insert(item.id);
    }
    return ids;
}

void checkIntegrity(const Harness &h)
{
    std::map<QString, QSet<QString>> pinsByConnector;
    for (const Connector &c : h.connectors) {
        const qsizetype count = qsizetype(c.pins.size());
        if (count < kMinPins || count > kMaxPins)
            fail(Tr::tr("Connector \"%1\" has %2 pins; allowed range is %3-%4.")
                     .arg(c.label)
                     .arg(count)
                     .arg(kMinPins)
                     .arg(kMaxPins));
        if (pinsByConnector.count(c.id))
            fail(Tr::tr("Duplicate connector id \"%1\".").arg(c.id));
        pinsByConnector[c.id] = uniqueIds(c.pins, Tr::tr("pin"));
    }
    uniqueIds(h.modules, Tr::tr("module"));
    const QSet<QString> splices = uniqueIds(h.splices, Tr::tr("splice"));
    const QSet<QString> freeEnds = uniqueIds(h.freeEnds, Tr::tr("free end"));
    for (const FreeEnd &f : h.freeEnds) {
        if (!f.pairedCutId.isEmpty() && (f.pairedCutId == f.id || !freeEnds.contains(f.pairedCutId)))
            fail(Tr::tr("Cut end \"%1\" is paired with missing free end \"%2\".").arg(f.id, f.pairedCutId));
    }
    const QSet<QString> nodes = uniqueIds(h.layoutNodes, Tr::tr("layout node"));
    const QSet<QString> segments = uniqueIds(h.layoutSegments, Tr::tr("layout segment"));
    uniqueIds(h.notes, Tr::tr("note"));
    uniqueIds(h.bomExtras, Tr::tr("BOM row"));
    uniqueIds(h.accessories, Tr::tr("layout accessory"));
    uniqueIds(h.components, Tr::tr("component"));

    auto checkEnd = [&](const Wire &w, const WireEnd &end) {
        if (const auto *pin = std::get_if<PinRef>(&end)) {
            const auto it = pinsByConnector.find(pin->connectorId);
            if (it == pinsByConnector.end())
                fail(Tr::tr("Wire \"%1\" references missing connector \"%2\".").arg(w.id, pin->connectorId));
            if (!it->second.contains(pin->pinId))
                fail(Tr::tr("Wire \"%1\" references missing pin \"%2\".").arg(w.id, pin->pinId));
        } else if (const auto *splice = std::get_if<SpliceRef>(&end)) {
            if (!splices.contains(splice->spliceId))
                fail(Tr::tr("Wire \"%1\" references missing splice \"%2\".").arg(w.id, splice->spliceId));
        } else if (const auto *free = std::get_if<FreeEndRef>(&end)) {
            if (!freeEnds.contains(free->freeEndId))
                fail(Tr::tr("Wire \"%1\" references missing free end \"%2\".").arg(w.id, free->freeEndId));
        }
    };
    for (const Wire &w : h.wires) {
        checkEnd(w, w.endA);
        checkEnd(w, w.endB);
        for (const QString &segmentId : w.routeSegmentIds) {
            if (!segments.contains(segmentId))
                fail(Tr::tr("Wire \"%1\" routes through missing segment \"%2\".").arg(w.id, segmentId));
        }
    }
    QSet<QString> referenced;
    for (const LayoutNode &n : h.layoutNodes) {
        if (!n.sharedRefIds.empty()
            && (n.type == LayoutNodeType::Connector || n.type == LayoutNodeType::Branch || n.refId.isEmpty()))
            fail(Tr::tr("Layout node \"%1\" shares its point but holds no splice or free end itself.").arg(n.id));
        for (const QString &id : n.sharedRefIds) {
            if (!splices.contains(id) && !freeEnds.contains(id))
                fail(Tr::tr("Layout node \"%1\" references missing item \"%2\".").arg(n.id, id));
            if (referenced.contains(id))
                fail(Tr::tr("More than one layout node references \"%1\".").arg(id));
            referenced.insert(id);
        }
        if (n.refId.isEmpty())
            continue;
        bool ok = false;
        switch (n.type) {
        case LayoutNodeType::Connector:
            ok = pinsByConnector.count(n.refId) > 0;
            break;
        case LayoutNodeType::Splice:
            ok = splices.contains(n.refId);
            break;
        case LayoutNodeType::FlyingLead:
        case LayoutNodeType::Eyelet:
            ok = freeEnds.contains(n.refId);
            break;
        case LayoutNodeType::Branch:
            break;
        }
        if (!ok)
            fail(Tr::tr("Layout node \"%1\" references missing item \"%2\".").arg(n.id, n.refId));
        if (referenced.contains(n.refId))
            fail(Tr::tr("More than one layout node references \"%1\".").arg(n.refId));
        referenced.insert(n.refId);
    }
    for (const LayoutSegment &s : h.layoutSegments) {
        if (!nodes.contains(s.nodeA) || !nodes.contains(s.nodeB))
            fail(Tr::tr("Layout segment \"%1\" references a missing node.").arg(s.id));
        if (s.nodeA == s.nodeB)
            fail(Tr::tr("Layout segment \"%1\" starts and ends at the same node.").arg(s.id));
        if (s.lengthMm < 0)
            fail(Tr::tr("Layout segment \"%1\" has a negative length.").arg(s.id));
    }
    const QSet<QString> wires = uniqueIds(h.wires, Tr::tr("wire"));
    uniqueIds(h.cables, Tr::tr("cable"));
    QSet<QString> shields; // a shield wire belongs to one cable only, and is no conductor
    QSet<QString> conductors;
    for (const Cable &c : h.cables) {
        if (c.wireIds.size() < 2)
            fail(Tr::tr("Cable \"%1\" has fewer than two wires.").arg(c.id));
        QSet<QString> seen;
        for (const QString &id : c.wireIds) {
            if (!wires.contains(id))
                fail(Tr::tr("Cable \"%1\" references missing wire \"%2\".").arg(c.id, id));
            if (seen.contains(id))
                fail(Tr::tr("Cable \"%1\" lists wire \"%2\" more than once.").arg(c.id, id));
            seen.insert(id);
            conductors.insert(id);
        }
        if (c.shielded()) {
            if (!wires.contains(c.shieldWireId))
                fail(Tr::tr("Cable \"%1\" references missing shield wire \"%2\".").arg(c.id, c.shieldWireId));
            if (shields.contains(c.shieldWireId))
                fail(Tr::tr("Wire \"%1\" is the shield of more than one cable.").arg(c.shieldWireId));
            shields.insert(c.shieldWireId);
        }
        if ((c.layLengthMm && *c.layLengthMm <= 0) || (c.jacketOdMm && *c.jacketOdMm <= 0))
            fail(Tr::tr("Cable \"%1\" has a length or diameter that is not positive.").arg(c.id));
    }
    for (const QString &id : std::as_const(shields)) {
        if (conductors.contains(id))
            fail(Tr::tr("Wire \"%1\" is both a shield and a cable conductor.").arg(id));
    }
    for (const LayoutAccessory &a : h.accessories) {
        if (!segments.contains(a.segmentId))
            fail(Tr::tr("Layout accessory \"%1\" is on a missing segment.").arg(a.id));
        if (a.offsetMm < 0 || a.coverLengthMm < 0)
            fail(Tr::tr("Layout accessory \"%1\" has a negative length.").arg(a.id));
    }
}

// ---- writing --------------------------------------------------------------

// Optional text keys: written only when set.
void setOrRemove(QJsonObject &o, const QString &key, const QString &value)
{
    if (value.isEmpty())
        o.remove(key);
    else
        o[key] = value;
}

QJsonObject writePin(const Pin &p)
{
    QJsonObject o = p.extra;
    o[u"id"] = p.id;
    o[u"label"] = p.label;
    o[u"circuitText"] = p.circuitText;
    o[u"terminalPartNumber"] = p.terminalPartNumber;
    o[u"sealPartNumber"] = p.sealPartNumber;
    o[u"isCavityPlug"] = p.isCavityPlug;
    o[u"plugPartNumber"] = p.plugPartNumber;
    o[u"notes"] = p.notes;
    return o;
}

QJsonObject writeConnector(const Connector &c)
{
    QJsonObject o = c.extra;
    o[u"id"] = c.id;
    o[u"label"] = c.label;
    o[u"partNumber"] = c.partNumber;
    o[u"manufacturer"] = c.manufacturer;
    o[u"description"] = c.description;
    o[u"gender"] = enumToString(kGenders, c.gender);
    o[u"notes"] = c.notes;
    o[u"backshellPartNumber"] = c.backshellPartNumber;
    o[u"strainReliefPartNumber"] = c.strainReliefPartNumber;
    if (c.factory)
        o[u"factory"] = true;
    else
        o.remove(u"factory");
    setOrRemove(o, u"module"_s, c.moduleId);
    setOrRemove(o, u"mateId"_s, c.mateId);
    setOrRemove(o, u"panel"_s, c.panel);
    QJsonArray pins;
    for (const Pin &p : c.pins)
        pins.append(writePin(p));
    o[u"pins"] = pins;
    return o;
}

QJsonObject writeWireEnd(const WireEnd &end)
{
    QJsonObject o;
    if (const auto *pin = std::get_if<PinRef>(&end)) {
        o[u"type"] = QStringLiteral("pin");
        o[u"connectorId"] = pin->connectorId;
        o[u"pinId"] = pin->pinId;
    } else if (const auto *splice = std::get_if<SpliceRef>(&end)) {
        o[u"type"] = QStringLiteral("splice");
        o[u"spliceId"] = splice->spliceId;
    } else {
        o[u"type"] = QStringLiteral("free");
        o[u"freeEndId"] = std::get<FreeEndRef>(end).freeEndId;
    }
    return o;
}

QJsonObject writeWire(const Wire &w)
{
    QJsonObject o = w.extra;
    o[u"id"] = w.id;
    o[u"name"] = w.name;
    o[u"circuitId"] = w.circuitId;
    o[u"endA"] = writeWireEnd(w.endA);
    o[u"endB"] = writeWireEnd(w.endB);
    o[u"baseColor"] = w.baseColor;
    o[u"stripeColor"] = w.stripeColor;
    o[u"gauge"] = QJsonObject{{u"value"_s, w.gauge.value},
                              {u"system"_s, enumToString(kGaugeSystems, w.gauge.system)}};
    o[u"wireTypeId"] = w.wireTypeId;
    o.remove(u"conductorKind");
    if (w.lengthOverrideMm)
        o[u"lengthOverrideMm"] = *w.lengthOverrideMm;
    else
        o.remove(u"lengthOverrideMm");
    if (w.factory)
        o[u"factory"] = true;
    else
        o.remove(u"factory");
    if (w.currentA)
        o[u"currentA"] = *w.currentA;
    else
        o.remove(u"currentA");
    setOrRemove(o, u"currentSource"_s, w.currentSource);
    for (auto [key, lead] : {std::pair{u"leadA"_s, w.leadA}, std::pair{u"leadB"_s, w.leadB}}) {
        if (lead == WireLead::Auto)
            o.remove(key);
        else
            o[key] = enumToString(kWireLeads, lead);
    }
    QJsonArray route;
    for (const QString &id : w.routeSegmentIds)
        route.append(id);
    o[u"routeSegmentIds"] = route;
    return o;
}

// Written only when there is one.
void writeSymbol(QJsonObject &o, SchematicSymbol symbol)
{
    if (symbol == SchematicSymbol::None)
        o.remove(u"symbol");
    else
        o[u"symbol"] = enumToString(kSchematicSymbols, symbol);
}

QJsonObject writeCable(const Cable &c)
{
    QJsonObject o = c.extra;
    o[u"id"] = c.id;
    o[u"label"] = c.label;
    QJsonArray wires;
    for (const QString &id : c.wireIds)
        wires.append(id);
    o[u"wireIds"] = wires;
    o[u"twisted"] = c.twisted;
    for (auto [key, value] : {std::pair{u"layLengthMm"_s, c.layLengthMm}, std::pair{u"jacketOdMm"_s, c.jacketOdMm}}) {
        if (value)
            o[key] = *value;
        else
            o.remove(key);
    }
    o[u"shieldWireId"] = c.shieldWireId;
    o[u"source"] = enumToString(kCableSources, c.source);
    o[u"partNumber"] = c.partNumber;
    o[u"shieldPartNumber"] = c.shieldPartNumber;
    o[u"notes"] = c.notes;
    return o;
}

QJsonObject writeSplice(const Splice &s)
{
    QJsonObject o = s.extra;
    o[u"id"] = s.id;
    o[u"label"] = s.label;
    o[u"partNumber"] = s.partNumber;
    writeSymbol(o, s.symbol);
    setOrRemove(o, u"module"_s, s.moduleId);
    return o;
}

QJsonObject writeFreeEnd(const FreeEnd &f)
{
    QJsonObject o = f.extra;
    o[u"id"] = f.id;
    o[u"kind"] = enumToString(kFreeEndKinds, f.kind);
    o[u"label"] = f.label;
    o[u"terminalPartNumber"] = f.terminalPartNumber;
    writeSymbol(o, f.symbol);
    if (!f.pairedCutId.isEmpty())
        o[u"pairedCutId"] = f.pairedCutId;
    setOrRemove(o, u"module"_s, f.moduleId);
    return o;
}

QJsonObject writeLayoutNode(const LayoutNode &n)
{
    QJsonObject o = n.extra;
    o[u"id"] = n.id;
    o[u"type"] = enumToString(kLayoutNodeTypes, n.type);
    o[u"refId"] = n.refId;
    if (!n.sharedRefIds.empty()) {
        QJsonArray shared;
        for (const QString &id : n.sharedRefIds)
            shared.append(id);
        o[u"sharedRefIds"] = shared;
    }
    o[u"position"] = QJsonObject{{u"x"_s, n.position.x()}, {u"y"_s, n.position.y()}};
    if (n.vehiclePos)
        o[u"vehicle"] = writeVec3(*n.vehiclePos);
    else
        o.remove(u"vehicle");
    if (n.autoPlaced)
        o[u"autoPlaced"] = true;
    else
        o.remove(u"autoPlaced");
    if (n.vehicleEstimated)
        o[u"vehicleEstimated"] = true;
    else
        o.remove(u"vehicleEstimated");
    return o;
}

QJsonArray writePorts(const std::vector<ComponentPort> &ports)
{
    QJsonArray array;
    for (const ComponentPort &p : ports) {
        QJsonObject o = p.extra;
        o[u"id"] = p.id;
        o[u"name"] = p.name;
        o[u"kind"] = enumToString(kPortKinds, p.kind);
        setOrRemove(o, u"partNumber"_s, p.partNumber);
        setOrRemove(o, u"face"_s, p.face ? enumToString(kComponentFaces, *p.face) : QString());
        for (const auto &[key, value] : {std::pair{u"acrossMm"_s, p.acrossMm}, std::pair{u"upMm"_s, p.upMm}}) {
            if (value)
                o[key] = *value;
            else
                o.remove(key);
        }
        if (p.positionConfirmed)
            o[u"positionConfirmed"] = true;
        else
            o.remove(u"positionConfirmed");
        setOrRemove(o, u"connectorId"_s, p.connectorId);
        setOrRemove(o, u"notes"_s, p.notes);
        array.append(o);
    }
    return array;
}

QJsonObject writeComponent(const Component &c)
{
    QJsonObject o = c.extra;
    o[u"id"] = c.id;
    o[u"name"] = c.name;
    setOrRemove(o, u"partNumber"_s, c.partNumber);
    setOrRemove(o, u"manufacturer"_s, c.manufacturer);
    o[u"size"] = writeVec3(c.sizeMm);
    if (c.flangeLengthMm)
        o[u"flangeLengthMm"] = *c.flangeLengthMm;
    else
        o.remove(u"flangeLengthMm");
    setOrRemove(o, u"sizeSource"_s, c.sizeSource);
    if (c.sizeConfirmed)
        o[u"sizeConfirmed"] = true;
    else
        o.remove(u"sizeConfirmed");
    o[u"ports"] = writePorts(c.ports);
    setOrRemove(o, u"mountingNotes"_s, c.mountingNotes);
    if (c.vehiclePos) {
        o[u"vehicle"] = writeVec3(*c.vehiclePos);
        o[u"up"] = writeVec3(c.up);
        o[u"turnDeg"] = c.turnDeg;
    } else {
        o.remove(u"vehicle");
        o.remove(u"up");
        o.remove(u"turnDeg");
    }
    setOrRemove(o, u"notes"_s, c.notes);
    if (c.vehicleEstimated)
        o[u"vehicleEstimated"] = true;
    else
        o.remove(u"vehicleEstimated");
    return o;
}

QJsonObject writeAccessory(const LayoutAccessory &a)
{
    QJsonObject o = a.extra;
    o[u"id"] = a.id;
    o[u"kind"] = enumToString(kAccessoryKinds, a.kind);
    o[u"segmentId"] = a.segmentId;
    o[u"offsetMm"] = a.offsetMm;
    o[u"text"] = a.text;
    o[u"partNumber"] = a.partNumber;
    o[u"coverSleevingId"] = a.coverSleevingId;
    o[u"coverLengthMm"] = a.coverLengthMm;
    o[u"notes"] = a.notes;
    if (a.vehiclePos)
        o[u"vehicle"] = writeVec3(*a.vehiclePos);
    else
        o.remove(u"vehicle");
    if (a.panelId.isEmpty())
        o.remove(u"panel");
    else
        o[u"panel"] = a.panelId;
    return o;
}

QJsonObject writeLayoutSegment(const LayoutSegment &s)
{
    QJsonObject o = s.extra;
    o[u"id"] = s.id;
    o[u"nodeA"] = s.nodeA;
    o[u"nodeB"] = s.nodeB;
    o[u"lengthMm"] = s.lengthMm;
    if (s.lengthLocked)
        o[u"lengthLocked"] = true;
    else
        o.remove(u"lengthLocked");
    if (s.routeAuto)
        o[u"routeAuto"] = true;
    else
        o.remove(u"routeAuto");
    o[u"label"] = s.label;
    o[u"sleevingId"] = s.sleevingId;
    o[u"sleevingCoverage"] = enumToString(kSleevingCoverages, s.sleevingCoverage);
    if (s.addOnSleeving)
        o[u"addOnSleeving"] = true;
    if (s.bend)
        o[u"bend"] = QJsonObject{{u"x"_s, s.bend->x()}, {u"y"_s, s.bend->y()}};
    if (s.vehiclePath.empty()) {
        o.remove(u"vehiclePath");
    } else {
        QJsonArray path;
        for (const vehicle::Vec3 &v : s.vehiclePath)
            path.append(writeVec3(v));
        o[u"vehiclePath"] = path;
    }
    if (s.grommetPanels.isEmpty())
        o.remove(u"grommetPanels");
    else
        o[u"grommetPanels"] = QJsonArray::fromStringList(s.grommetPanels);
    return o;
}

QJsonObject writeNote(const Note &n)
{
    QJsonObject o = n.extra;
    o[u"id"] = n.id;
    o[u"text"] = n.text;
    o[u"position"] = QJsonObject{{u"x"_s, n.position.x()}, {u"y"_s, n.position.y()}};
    if (!n.sheetId.isEmpty())
        o[u"sheet"] = n.sheetId;
    if (n.frameSize)
        o[u"frame"] = QJsonObject{{u"width"_s, n.frameSize->width()}, {u"height"_s, n.frameSize->height()}};
    else
        o.remove(u"frame");
    return o;
}

QJsonObject writeSettings(const Settings &s)
{
    QJsonObject o = s.extra;
    o[u"packingFactor"] = s.packingFactor;
    o[u"serviceLoopPercent"] = s.serviceLoopPercent;
    QJsonObject strip;
    for (const auto &[type, mm] : s.stripAllowanceMm)
        strip[enumToString(kEndTypes, type)] = mm;
    o[u"stripAllowanceMm"] = strip;
    o[u"wasteFactorWirePercent"] = s.wasteFactorWirePercent;
    o[u"wasteFactorSleevingPercent"] = s.wasteFactorSleevingPercent;
    o[u"lengthRoundingIncrementMm"] = s.lengthRoundingIncrementMm;
    o[u"sleevingDiameterMarginPercent"] = s.sleevingDiameterMarginPercent;
    o[u"twistTakeUpPercent"] = s.twistTakeUpPercent;
    if (s.maxUntwistedMm)
        o[u"maxUntwistedMm"] = *s.maxUntwistedMm;
    else
        o.remove(u"maxUntwistedMm");
    if (s.maxSupportSpacingMm)
        o[u"maxSupportSpacingMm"] = *s.maxSupportSpacingMm;
    else
        o.remove(u"maxSupportSpacingMm");
    return o;
}

QJsonObject writeSchematic(const Schematic &schematic, const QJsonArray &notes)
{
    QJsonObject o = schematic.extra;
    QJsonObject placements;
    for (const auto &[key, p] : schematic.placements) {
        QJsonObject po = p.extra;
        po[u"x"] = p.position.x();
        po[u"y"] = p.position.y();
        po[u"collapsed"] = p.collapsed;
        po[u"maxVisibleRows"] = p.maxVisibleRows;
        if (!p.sheetId.isEmpty())
            po[u"sheet"] = p.sheetId;
        if (!p.alsoOn.empty()) {
            QJsonObject also;
            for (const auto &[sheet, pos] : p.alsoOn)
                also[sheet] = QJsonObject{{u"x"_s, pos.x()}, {u"y"_s, pos.y()}};
            po[u"alsoOn"] = also;
        }
        placements[key] = po;
    }
    o[u"placements"] = placements;
    QJsonArray sheets;
    for (const SchematicSheet &sheet : schematic.sheets) {
        QJsonObject so = sheet.extra;
        so[u"id"] = sheet.id;
        so[u"name"] = sheet.name;
        if (sheet.moduleId.isEmpty())
            so.remove(u"module");
        else
            so[u"module"] = sheet.moduleId;
        sheets.append(so);
    }
    o[u"sheets"] = sheets;
    o[u"notes"] = notes;
    return o;
}

Schematic readSchematic(ObjectReader r)
{
    Schematic schematic;
    const QJsonObject placements = r.object("placements");
    for (auto it = placements.begin(); it != placements.end(); ++it) {
        const QString context = QStringLiteral("schematic.placements.%1").arg(it.key());
        ObjectReader pr(requireObject(it.value(), context), context);
        SchematicPlacement p;
        p.position = QPointF(pr.number("x", 0.0), pr.number("y", 0.0));
        p.collapsed = pr.boolean("collapsed", false);
        p.maxVisibleRows = int(pr.number("maxVisibleRows", 0));
        if (p.maxVisibleRows < 0)
            fail(Tr::tr("%1: \"maxVisibleRows\" must not be negative.").arg(context));
        p.sheetId = pr.string("sheet");
        const QJsonObject also = pr.object("alsoOn");
        for (auto a = also.begin(); a != also.end(); ++a) {
            const QString alsoContext = context + QStringLiteral(".alsoOn.") + a.key();
            ObjectReader ar(requireObject(a.value(), alsoContext), alsoContext);
            p.alsoOn[a.key()] = QPointF(ar.number("x", 0.0), ar.number("y", 0.0));
        }
        p.extra = pr.extra();
        schematic.placements[it.key()] = p;
    }
    std::vector<SchematicSheet> sheets =
        readArray<SchematicSheet>(r.array("sheets"), QStringLiteral("schematic.sheets"), [](ObjectReader sr) {
            SchematicSheet sheet;
            sheet.id = sr.id();
            sheet.name = sr.string("name");
            sheet.moduleId = sr.string("module");
            sheet.extra = sr.extra();
            return sheet;
        });
    if (!sheets.empty()) {
        uniqueIds(sheets, Tr::tr("sheet"));
        schematic.sheets = std::move(sheets);
    }
    schematic.extra = r.extra();
    return schematic;
}

Gauge readGauge(ObjectReader r)
{
    Gauge g;
    g.value = r.number("value", 0.0);
    g.system = r.enumValue("system", kGaugeSystems, GaugeSystem::Awg);
    return g;
}

QJsonObject writeGauge(const Gauge &g)
{
    return QJsonObject{{u"value"_s, g.value}, {u"system"_s, enumToString(kGaugeSystems, g.system)}};
}

Library readLibrary(ObjectReader r)
{
    Library library;
    const QJsonArray types = r.array("wireTypes");
    for (qsizetype i = 0; i < types.size(); ++i) {
        const QString context = indexed(QStringLiteral("library.wireTypes"), i);
        ObjectReader typeReader(requireObject(types[i], context), context);
        WireType t;
        t.id = typeReader.id();
        t.name = typeReader.string("name");
        t.approximate = typeReader.boolean("approximate", false);
        const QJsonArray ods = typeReader.array("outerDiameters");
        for (qsizetype j = 0; j < ods.size(); ++j) {
            const QString odContext = indexed(context + QStringLiteral(".outerDiameters"), j);
            ObjectReader odr(requireObject(ods[j], odContext), odContext);
            WireOuterDiameter od;
            od.gauge = readGauge(ObjectReader(odr.object("gauge", true), odContext + QStringLiteral(".gauge")));
            od.odMm = odr.number("odMm", 0.0, true);
            if (od.odMm <= 0)
                fail(Tr::tr("%1: \"odMm\" must be positive.")
                         .arg(odContext));
            t.outerDiameters.push_back(od);
        }
        t.extra = typeReader.extra();
        if (library.wireType(t.id))
            fail(Tr::tr("Duplicate wire type id \"%1\".").arg(t.id));
        library.wireTypes.push_back(t);
    }
    auto strings = [](ObjectReader &reader, const char *key) {
        QStringList list;
        const QJsonArray values = reader.array(key);
        for (qsizetype i = 0; i < values.size(); ++i) {
            if (!values[i].isString())
                fail(Tr::tr("%1 must be a string.")
                         .arg(indexed(reader.context() + u'.' + QLatin1StringView(key), i)));
            list << values[i].toString();
        }
        return list;
    };
    auto optionalGauge = [](ObjectReader &reader, const char *key) -> std::optional<Gauge> {
        const QJsonObject o = reader.object(key);
        if (o.isEmpty())
            return std::nullopt;
        return readGauge(ObjectReader(o, reader.context() + u'.' + QLatin1StringView(key)));
    };
    const QJsonArray connectorParts = r.array("connectorParts");
    for (qsizetype i = 0; i < connectorParts.size(); ++i) {
        const QString context = indexed(QStringLiteral("library.connectorParts"), i);
        ObjectReader pr(requireObject(connectorParts[i], context), context);
        ConnectorPart p;
        p.partNumber = pr.id("partNumber").trimmed();
        p.manufacturer = pr.string("manufacturer");
        p.family = pr.string("family");
        p.description = pr.string("description");
        p.gender = pr.enumValue("gender", kGenders, Gender::None);
        p.cavityLabels = strings(pr, "cavityLabels");
        p.terminals = strings(pr, "terminals");
        p.seals = strings(pr, "seals");
        p.plugs = strings(pr, "plugs");
        p.contactSize = pr.string("contactSize");
        p.panelMount = pr.boolean("panelMount", false);
        p.matingPart = pr.string("matingPart").trimmed();
        p.source = pr.string("source");
        p.approximate = pr.boolean("approximate", false);
        p.studThread = pr.string("studThread").trimmed();
        p.extra = pr.extra();
        if (library.connectorPart(p.partNumber))
            fail(Tr::tr("Duplicate connector part number \"%1\".").arg(p.partNumber));
        library.connectorParts.push_back(p);
    }
    const QJsonArray componentParts = r.array("componentParts");
    for (qsizetype i = 0; i < componentParts.size(); ++i) {
        const QString context = indexed(QStringLiteral("library.componentParts"), i);
        ObjectReader pr(requireObject(componentParts[i], context), context);
        ComponentPart p;
        p.partNumber = pr.id("partNumber").trimmed();
        p.manufacturer = pr.string("manufacturer");
        p.description = pr.string("description");
        if (const QJsonArray size = pr.array("size"); !size.isEmpty())
            p.sizeMm = readVec3(size, context + QStringLiteral(".size"));
        p.flangeLengthMm = pr.optionalNumber("flangeLengthMm");
        p.source = pr.string("source");
        p.sizeConfirmed = pr.boolean("sizeConfirmed", false);
        p.ports = readPorts(pr);
        p.mountingNotes = pr.string("mountingNotes");
        p.extra = pr.extra();
        if (library.componentPart(p.partNumber))
            fail(Tr::tr("Duplicate component part number \"%1\".").arg(p.partNumber));
        library.componentParts.push_back(p);
    }
    const QJsonArray pinParts = r.array("pinParts");
    for (qsizetype i = 0; i < pinParts.size(); ++i) {
        const QString context = indexed(QStringLiteral("library.pinParts"), i);
        ObjectReader pr(requireObject(pinParts[i], context), context);
        PinPart p;
        p.kind = pr.enumValue("kind", kPinPartKinds, PinPartKind::Terminal);
        p.partNumber = pr.id("partNumber").trimmed();
        p.manufacturer = pr.string("manufacturer");
        p.description = pr.string("description");
        p.wireMin = optionalGauge(pr, "wireMin");
        p.wireMax = optionalGauge(pr, "wireMax");
        p.insulationMinMm = pr.optionalNumber("insulationMinMm");
        p.insulationMaxMm = pr.optionalNumber("insulationMaxMm");
        p.contactSize = pr.string("contactSize");
        p.ratedCurrentA = pr.optionalNumber("ratedCurrentA");
        if (p.ratedCurrentA && *p.ratedCurrentA <= 0)
            fail(Tr::tr("%1: \"ratedCurrentA\" must be positive.").arg(context));
        p.source = pr.string("source");
        p.approximate = pr.boolean("approximate", false);
        p.extra = pr.extra();
        if (library.pinPart(p.kind, p.partNumber))
            fail(Tr::tr("Duplicate %1 part number \"%2\".")
                     .arg(enumToString(kPinPartKinds, p.kind), p.partNumber));
        library.pinParts.push_back(p);
    }
    const QJsonArray sleevings = r.array("sleevings");
    for (qsizetype i = 0; i < sleevings.size(); ++i) {
        const QString context = indexed(QStringLiteral("library.sleevings"), i);
        ObjectReader sr(requireObject(sleevings[i], context), context);
        Sleeving s;
        s.id = sr.id();
        s.family = sr.string("family");
        s.kind = sr.enumValue("kind", kSleevingKinds, SleevingKind::Other);
        s.sizeLabel = sr.string("sizeLabel");
        s.innerDiameterMm = sr.number("innerDiameterMm", 0.0, true);
        s.recoveredDiameterMm = sr.optionalNumber("recoveredDiameterMm");
        s.approximate = sr.boolean("approximate", false);
        s.extra = sr.extra();
        if (library.sleeving(s.id))
            fail(Tr::tr("Duplicate sleeving id \"%1\".").arg(s.id));
        library.sleevings.push_back(s);
    }
    return library;
}

QJsonObject writeLibrary(const Library &library)
{
    QJsonArray types;
    for (const WireType &t : library.wireTypes) {
        QJsonObject o = t.extra;
        o[u"id"] = t.id;
        o[u"name"] = t.name;
        o[u"approximate"] = t.approximate;
        QJsonArray ods;
        for (const WireOuterDiameter &od : t.outerDiameters)
            ods.append(QJsonObject{{u"gauge"_s, writeGauge(od.gauge)}, {u"odMm"_s, od.odMm}});
        o[u"outerDiameters"] = ods;
        types.append(o);
    }
    QJsonArray sleevings;
    for (const Sleeving &s : library.sleevings) {
        QJsonObject o = s.extra;
        o[u"id"] = s.id;
        o[u"family"] = s.family;
        o[u"kind"] = enumToString(kSleevingKinds, s.kind);
        o[u"sizeLabel"] = s.sizeLabel;
        o[u"innerDiameterMm"] = s.innerDiameterMm;
        o[u"approximate"] = s.approximate;
        if (s.recoveredDiameterMm)
            o[u"recoveredDiameterMm"] = *s.recoveredDiameterMm;
        else
            o.remove(u"recoveredDiameterMm");
        sleevings.append(o);
    }
    QJsonArray connectorParts;
    for (const ConnectorPart &p : library.connectorParts) {
        QJsonObject o = p.extra;
        o[u"partNumber"] = p.partNumber;
        o[u"manufacturer"] = p.manufacturer;
        o[u"family"] = p.family;
        o[u"description"] = p.description;
        o[u"gender"] = enumToString(kGenders, p.gender);
        o[u"cavityLabels"] = QJsonArray::fromStringList(p.cavityLabels);
        o[u"terminals"] = QJsonArray::fromStringList(p.terminals);
        o[u"seals"] = QJsonArray::fromStringList(p.seals);
        o[u"plugs"] = QJsonArray::fromStringList(p.plugs);
        setOrRemove(o, u"contactSize"_s, p.contactSize);
        if (p.panelMount)
            o[u"panelMount"] = true;
        else
            o.remove(u"panelMount");
        setOrRemove(o, u"matingPart"_s, p.matingPart);
        setOrRemove(o, u"source"_s, p.source);
        o[u"approximate"] = p.approximate;
        setOrRemove(o, u"studThread"_s, p.studThread);
        connectorParts.append(o);
    }
    QJsonArray pinParts;
    for (const PinPart &p : library.pinParts) {
        QJsonObject o = p.extra;
        o[u"kind"] = enumToString(kPinPartKinds, p.kind);
        o[u"partNumber"] = p.partNumber;
        o[u"manufacturer"] = p.manufacturer;
        o[u"description"] = p.description;
        auto setOptional = [&o](const char16_t *key, const auto &value, auto write) {
            if (value)
                o[QStringView(key)] = write(*value);
            else
                o.remove(QStringView(key));
        };
        setOptional(u"wireMin", p.wireMin, writeGauge);
        setOptional(u"wireMax", p.wireMax, writeGauge);
        setOptional(u"insulationMinMm", p.insulationMinMm, [](double v) { return QJsonValue(v); });
        setOptional(u"insulationMaxMm", p.insulationMaxMm, [](double v) { return QJsonValue(v); });
        setOrRemove(o, u"contactSize"_s, p.contactSize);
        setOptional(u"ratedCurrentA", p.ratedCurrentA, [](double v) { return QJsonValue(v); });
        setOrRemove(o, u"source"_s, p.source);
        o[u"approximate"] = p.approximate;
        pinParts.append(o);
    }
    QJsonObject out{{u"wireTypes"_s, types},
                    {u"sleevings"_s, sleevings},
                    {u"connectorParts"_s, connectorParts},
                    {u"pinParts"_s, pinParts}};
    if (!library.componentParts.empty()) {
        QJsonArray components;
        for (const ComponentPart &p : library.componentParts) {
            QJsonObject o = p.extra;
            o[u"partNumber"] = p.partNumber;
            setOrRemove(o, u"manufacturer"_s, p.manufacturer);
            setOrRemove(o, u"description"_s, p.description);
            o[u"size"] = writeVec3(p.sizeMm);
            if (p.flangeLengthMm)
                o[u"flangeLengthMm"] = *p.flangeLengthMm;
            else
                o.remove(u"flangeLengthMm");
            setOrRemove(o, u"source"_s, p.source);
            if (p.sizeConfirmed)
                o[u"sizeConfirmed"] = true;
            else
                o.remove(u"sizeConfirmed");
            o[u"ports"] = writePorts(p.ports);
            setOrRemove(o, u"mountingNotes"_s, p.mountingNotes);
            components.append(o);
        }
        out[u"componentParts"] = components;
    }
    return out;
}

// Placements whose item no longer exists carry no information; drop them.
void dropOrphanPlacements(Harness &h)
{
    QSet<QString> keys;
    for (const Connector &c : h.connectors)
        keys.insert(c.id);
    for (const Splice &s : h.splices)
        keys.insert(s.id);
    for (const FreeEnd &f : h.freeEnds)
        keys.insert(f.id);
    for (const Wire &w : h.wires) {
        keys.insert(w.id); // the wire's route (x of its vertical run)
        keys.insert(Schematic::wireSheetKey(w.id));
    }
    std::erase_if(h.schematic.placements, [&](const auto &entry) { return !keys.contains(entry.first); });
}

// Sheet ids that name no sheet (e.g. from a pasted fragment) mean the first sheet; store
// them as empty so later sheet edits treat them the same way.
void clearUnknownSheetIds(Harness &h)
{
    QSet<QString> ids;
    for (const SchematicSheet &sheet : h.schematic.sheets)
        ids.insert(sheet.id);
    // A wire's own sheet that no longer exists: the wire has none (see wireSheets()).
    std::erase_if(h.schematic.placements, [&](const auto &entry) {
        return entry.first.endsWith(QLatin1StringView("#sheet")) && !ids.contains(entry.second.sheetId);
    });
    for (auto &[key, p] : h.schematic.placements) {
        if (!ids.contains(p.sheetId))
            p.sheetId.clear();
        const QString home = h.schematic.resolvedSheetId(p.sheetId);
        std::erase_if(p.alsoOn, [&](const auto &entry) { return !ids.contains(entry.first) || entry.first == home; });
    }
    for (Note &n : h.notes) {
        if (!ids.contains(n.sheetId))
            n.sheetId.clear();
    }
}

template<typename T, typename WriteFn>
QByteArray toJsonArrayBytes(const std::vector<T> &items, WriteFn write)
{
    QJsonArray array;
    for (const T &item : items)
        array.append(write(item));
    return QJsonDocument(array).toJson(QJsonDocument::Indented);
}

bool isKnownEntry(const QString &name)
{
    return name == kManifestEntry || name == kHarnessEntry || name == kConnectorsEntry
           || name == kWiresEntry || name == kCablesEntry || name == kSplicesEntry || name == kFreeEndsEntry || name == kLayoutEntry
           || name == kSchematicEntry || name == kLibraryEntry || name == kBomEntry;
}

} // namespace

ZipEntries serializeHarness(const Harness &h)
{
    ZipEntries entries;
    for (const auto &[name, data] : h.otherEntries) {
        if (!isKnownEntry(name))
            entries[name] = data;
    }

    QJsonObject harness = h.extra;
    harness[u"name"] = h.info.name;
    harness[u"description"] = h.info.description;
    harness[u"partNumber"] = h.info.partNumber;
    harness[u"revision"] = h.info.revision;
    harness[u"author"] = h.info.author;
    harness[u"units"] = unitsSymbol(h.info.units);
    setOrRemove(harness, u"vehiclePackage"_s, h.info.vehiclePackage);
    harness[u"settings"] = writeSettings(h.settings);
    if (h.modules.empty()) {
        harness.remove(u"modules");
    } else {
        QJsonArray modules;
        for (const Module &m : h.modules) {
            QJsonObject o = m.extra;
            o[u"id"] = m.id;
            o[u"name"] = m.name;
            setOrRemove(o, u"partNumber"_s, m.partNumber);
            setOrRemove(o, u"notes"_s, m.notes);
            modules.append(o);
        }
        harness[u"modules"] = modules;
    }
    entries[QString(kHarnessEntry)] = QJsonDocument(harness).toJson(QJsonDocument::Indented);

    entries[QString(kConnectorsEntry)] = toJsonArrayBytes(h.connectors, writeConnector);
    entries[QString(kWiresEntry)] = toJsonArrayBytes(h.wires, writeWire);
    entries[QString(kCablesEntry)] = toJsonArrayBytes(h.cables, writeCable);
    entries[QString(kSplicesEntry)] = toJsonArrayBytes(h.splices, writeSplice);
    entries[QString(kFreeEndsEntry)] = toJsonArrayBytes(h.freeEnds, writeFreeEnd);

    QJsonArray nodes;
    for (const LayoutNode &n : h.layoutNodes)
        nodes.append(writeLayoutNode(n));
    QJsonArray segments;
    for (const LayoutSegment &s : h.layoutSegments)
        segments.append(writeLayoutSegment(s));
    QJsonArray accessories;
    for (const LayoutAccessory &a : h.accessories)
        accessories.append(writeAccessory(a));
    // Each canvas file holds its own notes.
    QJsonArray layoutNotes;
    QJsonArray schematicNotes;
    for (const Note &n : h.notes)
        (n.canvas == NoteCanvas::Layout ? layoutNotes : schematicNotes).append(writeNote(n));
    QJsonObject layout{{u"nodes"_s, nodes},
                       {u"segments"_s, segments},
                       {u"accessories"_s, accessories},
                       {u"notes"_s, layoutNotes}};
    if (!h.components.empty()) {
        QJsonArray components;
        for (const Component &c : h.components)
            components.append(writeComponent(c));
        layout[u"components"] = components;
    }
    entries[QString(kLayoutEntry)] = QJsonDocument(layout).toJson(QJsonDocument::Indented);
    entries[QString(kSchematicEntry)] =
        QJsonDocument(writeSchematic(h.schematic, schematicNotes)).toJson(QJsonDocument::Indented);
    entries[QString(kLibraryEntry)] = serializeLibrary(h.library);
    QJsonArray extras;
    for (const BomExtra &e : h.bomExtras) {
        QJsonObject o = e.extra;
        o[u"id"] = e.id;
        o[u"partNumber"] = e.partNumber;
        o[u"description"] = e.description;
        o[u"quantity"] = e.quantity;
        o[u"unit"] = e.unit;
        o[u"notes"] = e.notes;
        extras.append(o);
    }
    entries[QString(kBomEntry)] =
        QJsonDocument(QJsonObject{{u"extras"_s, extras}}).toJson(QJsonDocument::Indented);
    return entries;
}

std::optional<Harness> deserializeHarness(const ZipEntries &entries, QString *error)
{
    try {
        Harness h;

        const QJsonDocument harnessDoc = parseEntry(entries, kHarnessEntry, true);
        if (!harnessDoc.isObject())
            fail(Tr::tr("\"%1\" must contain a JSON object.").arg(kHarnessEntry));
        ObjectReader r(harnessDoc.object(), QStringLiteral("harness"));
        h.info.name = r.string("name");
        h.info.description = r.string("description");
        h.info.partNumber = r.string("partNumber");
        h.info.revision = r.string("revision");
        h.info.author = r.string("author");
        h.info.vehiclePackage = r.string("vehiclePackage");
        const QString units = r.string("units");
        if (!units.isEmpty()) {
            const auto parsed = unitsFromSymbol(units);
            if (!parsed)
                fail(Tr::tr("harness: unknown value \"%1\" for \"units\".").arg(units));
            h.info.units = *parsed;
        }
        h.settings = readSettings(ObjectReader(r.object("settings"), QStringLiteral("settings")));
        h.modules = readArray<Module>(r.array("modules"), QStringLiteral("harness.modules"), [](ObjectReader m) {
            Module module;
            module.id = m.id();
            module.name = m.string("name");
            module.partNumber = m.string("partNumber");
            module.notes = m.string("notes");
            module.extra = m.extra();
            return module;
        });
        h.extra = r.extra();

        h.connectors = readArray<Connector>(entryArray(entries, kConnectorsEntry),
                                            QStringLiteral("connectors"), readConnector);
        h.wires = readArray<Wire>(entryArray(entries, kWiresEntry), QStringLiteral("wires"), readWire);
        h.cables = readArray<Cable>(entryArray(entries, kCablesEntry), QStringLiteral("cables"), readCable);
        h.splices = readArray<Splice>(entryArray(entries, kSplicesEntry), QStringLiteral("splices"),
                                      readSplice);
        h.freeEnds = readArray<FreeEnd>(entryArray(entries, kFreeEndsEntry), QStringLiteral("freeEnds"),
                                        readFreeEnd);

        const QJsonDocument layoutDoc = parseEntry(entries, kLayoutEntry, false);
        if (!layoutDoc.isNull()) {
            if (!layoutDoc.isObject())
                fail(Tr::tr("\"%1\" must contain a JSON object.").arg(kLayoutEntry));
            ObjectReader layout(layoutDoc.object(), QStringLiteral("layout"));
            h.layoutNodes = readArray<LayoutNode>(layout.array("nodes"), QStringLiteral("layout.nodes"),
                                                  readLayoutNode);
            h.layoutSegments = readArray<LayoutSegment>(layout.array("segments"),
                                                        QStringLiteral("layout.segments"),
                                                        readLayoutSegment);
            h.accessories = readArray<LayoutAccessory>(layout.array("accessories"),
                                                       QStringLiteral("layout.accessories"), readAccessory);
            h.notes = readArray<Note>(layout.array("notes"), QStringLiteral("layout.notes"),
                                      [](ObjectReader r) { return readNote(std::move(r), NoteCanvas::Layout); });
            h.components = readArray<Component>(layout.array("components"), QStringLiteral("layout.components"),
                                                readComponent);
            // Unknown top-level keys in layout.json are not preserved in v1.
        }

        const QJsonDocument schematicDoc = parseEntry(entries, kSchematicEntry, false);
        if (!schematicDoc.isNull()) {
            if (!schematicDoc.isObject())
                fail(Tr::tr("\"%1\" must contain a JSON object.").arg(kSchematicEntry));
            ObjectReader schematic(schematicDoc.object(), QStringLiteral("schematic"));
            const std::vector<Note> notes =
                readArray<Note>(schematic.array("notes"), QStringLiteral("schematic.notes"),
                                [](ObjectReader r) { return readNote(std::move(r), NoteCanvas::Schematic); });
            h.notes.insert(h.notes.end(), notes.begin(), notes.end());
            h.schematic = readSchematic(std::move(schematic));
        }

        const QJsonDocument libraryDoc = parseEntry(entries, kLibraryEntry, false);
        if (!libraryDoc.isNull()) {
            if (!libraryDoc.isObject())
                fail(Tr::tr("\"%1\" must contain a JSON object.").arg(kLibraryEntry));
            h.library = readLibrary(ObjectReader(libraryDoc.object(), QStringLiteral("library")));
        }

        const QJsonDocument bomDoc = parseEntry(entries, kBomEntry, false);
        if (!bomDoc.isNull()) {
            if (!bomDoc.isObject())
                fail(Tr::tr("\"%1\" must contain a JSON object.").arg(kBomEntry));
            ObjectReader bom(bomDoc.object(), QStringLiteral("bom"));
            h.bomExtras = readArray<BomExtra>(bom.array("extras"), QStringLiteral("bom.extras"), [](ObjectReader r) {
                BomExtra e;
                e.id = r.id();
                e.partNumber = r.string("partNumber");
                e.description = r.string("description");
                e.quantity = r.number("quantity", 1.0);
                e.unit = r.string("unit");
                e.notes = r.string("notes");
                e.extra = r.extra();
                return e;
            });
        }

        for (const auto &[name, data] : entries) {
            if (!isKnownEntry(name))
                h.otherEntries[name] = data;
        }

        checkIntegrity(h);
        dropOrphanPlacements(h);
        clearUnknownSheetIds(h);
        return h;
    } catch (const FormatError &e) {
        if (error)
            *error = e.message;
        return std::nullopt;
    }
}

QByteArray serializeLibrary(const Library &library)
{
    return QJsonDocument(writeLibrary(library)).toJson(QJsonDocument::Indented);
}

std::optional<Library> deserializeLibrary(const QByteArray &json, QString *error)
{
    try {
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject())
            fail(Tr::tr("The library is not valid JSON: %1").arg(parseError.errorString()));
        return readLibrary(ObjectReader(doc.object(), QStringLiteral("library")));
    } catch (const FormatError &e) {
        if (error)
            *error = e.message;
        return std::nullopt;
    }
}

} // namespace tbh::io
