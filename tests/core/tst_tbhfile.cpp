// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/FileFormat.h"
#include "io/HarnessJson.h"
#include "io/TbhFile.h"
#include "io/ZipArchive.h"
#include "model/Harness.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace tbh;
using namespace Qt::StringLiterals;

namespace {

// A small harness touching every model field and every wire-end variant.
Harness sampleHarness()
{
    Harness h;
    h.info = {u"Test harness"_s, u"Line one\nLine two"_s, u"TH-100"_s, u"B"_s, u"Bench"_s, Units::Inches};
    h.settings.packingFactor = 0.75;
    h.settings.serviceLoopPercent = 2.5;
    h.settings.stripAllowanceMm = {{EndType::Pin, 6.0}, {EndType::RingTerminal, 8.5}};
    h.settings.lengthRoundingIncrementMm = 5.0;
    h.settings.maxUntwistedMm = 50.0;
    h.settings.maxSupportSpacingMm = 457.2;
    h.createdAt = QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5, 678), QTimeZone::UTC);

    Connector ecu;
    ecu.id = u"c-ecu"_s;
    ecu.label = u"ECU-A"_s;
    ecu.partNumber = u"PN-1"_s;
    ecu.manufacturer = u"Maker"_s;
    ecu.gender = Gender::Female;
    ecu.backshellPartNumber = u"BS-1"_s;
    ecu.strainReliefPartNumber = u"TIE-4"_s;
    for (int i = 1; i <= 3; ++i) {
        Pin p;
        p.id = u"ecu-p%1"_s.arg(i);
        p.label = u"A%1"_s.arg(i);
        p.circuitText = u"Circuit %1"_s.arg(i);
        p.terminalPartNumber = u"T-1"_s;
        ecu.pins.push_back(p);
    }
    ecu.pins[2].isCavityPlug = true;
    ecu.pins[2].plugPartNumber = u"PLUG-1"_s;

    Connector sensor;
    sensor.id = u"c-sensor"_s;
    sensor.label = u"SENSOR"_s;
    sensor.gender = Gender::Male;
    sensor.pins.push_back(Pin{u"s-p1"_s, u"+"_s, u"5V"_s, {}, u"SEAL-1"_s, false, {}, u"note"_s, {}});
    sensor.factory = true;
    sensor.moduleId = u"m-engine"_s;
    sensor.mateId = u"c-ecu"_s;
    sensor.panel = u"Firewall"_s;
    ecu.mateId = u"c-sensor"_s;
    h.connectors = {ecu, sensor};
    h.modules = {Module{u"m-engine"_s, u"Engine"_s, u"ENG-1"_s, u"rear compartment"_s, {}},
                 Module{u"m-body"_s, u"Body"_s, {}, {}, {}}};

    h.splices.push_back(Splice{u"sp1"_s, u"S1"_s, u"SPL-1"_s, SchematicSymbol::Power, u"m-body"_s});

    Wire pinToPin;
    pinToPin.id = u"w1"_s;
    pinToPin.name = u"5V REF"_s;
    pinToPin.endA = PinRef{u"c-ecu"_s, u"ecu-p1"_s};
    pinToPin.endB = PinRef{u"c-sensor"_s, u"s-p1"_s};
    pinToPin.baseColor = u"RED"_s;
    pinToPin.stripeColor = u"#ffffff"_s;
    pinToPin.gauge = {20, GaugeSystem::Awg};
    pinToPin.lengthOverrideMm = 1234.5;
    pinToPin.routeSegmentIds = {u"seg1"_s};
    pinToPin.circuitId = u"C007"_s;
    pinToPin.currentA = 7.5;
    pinToPin.currentSource = u"fuse F3"_s;

    Wire toSplice;
    toSplice.id = u"w2"_s;
    toSplice.endA = PinRef{u"c-ecu"_s, u"ecu-p2"_s};
    toSplice.endB = SpliceRef{u"sp1"_s};
    toSplice.baseColor = u"BLK"_s;
    toSplice.gauge = {0.5, GaugeSystem::Mm2};
    toSplice.factory = true;
    toSplice.leadB = WireLead::Left;

    Wire toRing;
    toRing.id = u"w3"_s;
    toRing.endA = SpliceRef{u"sp1"_s};
    toRing.endB = FreeEndRef{u"fe-ring"_s};
    toRing.baseColor = u"BLK"_s;
    toRing.leadA = WireLead::Right;
    h.wires = {pinToPin, toSplice, toRing};
    Cable cable;
    cable.id = u"cb1"_s;
    cable.label = u"CAN"_s;
    cable.wireIds = {u"w1"_s, u"w2"_s};
    cable.layLengthMm = 25.4;
    cable.shieldWireId = u"w3"_s;
    cable.source = CableSource::Bought;
    cable.partNumber = u"CBL-2C"_s;
    cable.jacketOdMm = 4.2;
    cable.notes = u"drain to ECU only"_s;
    h.cables = {cable};
    h.freeEnds = {FreeEnd{u"fe-ring"_s, FreeEndKind::RingTerminal, u"GND"_s, u"RING-M6"_s, SchematicSymbol::Ground},
                  FreeEnd{u"fe-cut"_s, FreeEndKind::Cut, {}, {}, {}}};
    h.freeEnds[0].moduleId = u"m-body"_s;

    h.layoutNodes = {
        LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"c-ecu"_s, QPointF(0, 0), {}},
        LayoutNode{u"n2"_s, LayoutNodeType::Branch, {}, QPointF(100.25, -50), {}},
        LayoutNode{u"n3"_s, LayoutNodeType::Connector, u"c-sensor"_s, QPointF(300, 0), {}},
        LayoutNode{u"n4"_s, LayoutNodeType::Splice, u"sp1"_s, QPointF(150, 80), {}},
    };
    h.layoutSegments = {
        LayoutSegment{u"seg1"_s, u"n1"_s, u"n2"_s, 250.0, u"Trunk"_s, {}, SleevingCoverage::Full, std::nullopt, {}},
        LayoutSegment{u"seg2"_s, u"n2"_s, u"n3"_s, 0.1, {}, u"sleeve-x"_s, SleevingCoverage::Full, std::nullopt, {}},
        LayoutSegment{u"seg3"_s, u"n2"_s, u"n4"_s, 75.0, {}, {}, SleevingCoverage::Full, QPointF(0.5, -0.25), {}},
    };
    h.layoutSegments[1].addOnSleeving = true;
    h.layoutSegments[0].lengthLocked = true;
    LayoutAccessory label;
    label.id = u"acc1"_s;
    label.segmentId = u"seg1"_s;
    label.offsetMm = 50.8;
    label.text = u"ECU-A"_s;
    label.partNumber = u"LBL-1"_s;
    label.coverSleevingId = u"hs-clear"_s;
    label.coverLengthMm = 38.1;
    LayoutAccessory tie;
    tie.id = u"acc2"_s;
    tie.kind = AccessoryKind::Tie;
    tie.segmentId = u"seg3"_s;
    tie.notes = u"at the branch"_s;
    LayoutAccessory mount;
    mount.id = u"acc3"_s;
    mount.kind = AccessoryKind::Mount;
    mount.segmentId = u"seg3"_s;
    mount.offsetMm = 120;
    mount.partNumber = u"P-clamp 3/8"_s;
    mount.vehiclePos = vehicle::Vec3{1200, -450, 260};
    mount.panelId = u"floor"_s;
    h.accessories = {label, tie, mount};
    // Layout notes first: files list layout.json notes before schematic.json notes.
    h.notes = {Note{u"note1"_s, NoteCanvas::Layout, u"Signal is blue, not yellow"_s, QPointF(-40, 120.5), {}},
               Note{u"note2"_s, NoteCanvas::Schematic, u"Check ECU pinout rev B"_s, QPointF(500, -80), {}}};

    h.otherEntries[u"future.json"_s] = QByteArrayLiteral("{\"future\": true}\n");
    h.bomExtras = {BomExtra{u"x1"_s, u"TAPE-19"_s, u"Cloth tape"_s, 2.5, u"roll"_s, {}, {}}};
    h.schematic.placements[u"c-ecu"_s] = SchematicPlacement{QPointF(10, 20), false, 40, {}};
    h.schematic.placements[u"sp1"_s] = SchematicPlacement{QPointF(-5.5, 7), true, 0, {}};
    h.schematic.placements[u"fe-ring"_s] = SchematicPlacement{QPointF(400, 0), false, 0, {}};
    return h;
}

io::ZipEntries readRaw(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return io::readZip(file.readAll(), nullptr).value_or(io::ZipEntries{});
}

void writeRaw(const QString &path, const io::ZipEntries &entries)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(io::writeZip(entries, nullptr).value());
}

QByteArray toBytes(const QJsonObject &o)
{
    return QJsonDocument(o).toJson();
}

QByteArray toBytes(const QJsonArray &a)
{
    return QJsonDocument(a).toJson();
}

} // namespace

class TestTbhFile : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString path(const QString &name) const { return m_dir.filePath(name); }

    // Writes the sample, applies `edit` to the raw entries, and returns the read error.
    template<typename Edit>
    QString readErrorAfter(Edit edit)
    {
        const QString file = path(u"edited.tbh"_s);
        if (!io::writeTbhFile(file, sampleHarness(), nullptr))
            return u"<write failed>"_s;
        io::ZipEntries entries = readRaw(file);
        edit(entries);
        writeRaw(file, entries);
        QString error;
        if (io::readTbhFile(file, &error))
            return {};
        return error;
    }

private slots:
    void roundTripPreservesEverything()
    {
        const Harness original = sampleHarness();
        const QString file = path(u"round.tbh"_s);
        QString error;
        QVERIFY2(io::writeTbhFile(file, original, &error), qPrintable(error));

        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        QVERIFY(loaded->info == original.info);
        QVERIFY(loaded->settings == original.settings);
        QCOMPARE(loaded->createdAt, original.createdAt);
        QVERIFY(loaded->connectors == original.connectors);
        QVERIFY(loaded->wires == original.wires);
        QVERIFY(loaded->cables == original.cables);
        QVERIFY(loaded->splices == original.splices);
        QVERIFY(loaded->layoutNodes == original.layoutNodes);
        QVERIFY(loaded->layoutSegments == original.layoutSegments);
        QVERIFY(loaded->accessories == original.accessories);
        QVERIFY(loaded->notes == original.notes);
        QVERIFY(loaded->otherEntries == original.otherEntries);
        QVERIFY(loaded->schematic == original.schematic);
        QVERIFY(loaded->bomExtras == original.bomExtras);
        QVERIFY(*loaded == original);
    }

    void modulesAndBulkheadFieldsAreWrittenOnlyWhenSet()
    {
        const QString file = path(u"modules.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        const io::ZipEntries entries = readRaw(file);
        const QJsonObject harness = QJsonDocument::fromJson(entries.at(QString(io::kHarnessEntry))).object();
        const QJsonArray modules = harness.value(u"modules").toArray();
        QCOMPARE(modules.size(), 2);
        QCOMPARE(modules[0].toObject().value(u"name").toString(), u"Engine"_s);
        QVERIFY(!modules[1].toObject().contains(u"partNumber")); // empty: not written
        const QJsonArray connectors = QJsonDocument::fromJson(entries.at(QString(io::kConnectorsEntry))).array();
        const QJsonObject ecu = connectors[0].toObject();
        const QJsonObject sensor = connectors[1].toObject();
        QVERIFY(!ecu.contains(u"module") && !ecu.contains(u"panel"));
        QCOMPARE(ecu.value(u"mateId").toString(), u"c-sensor"_s);
        QCOMPARE(sensor.value(u"module").toString(), u"m-engine"_s);
        QCOMPARE(sensor.value(u"panel").toString(), u"Firewall"_s);
        const QJsonArray wires = QJsonDocument::fromJson(entries.at(QString(io::kWiresEntry))).array();
        QCOMPARE(wires[0].toObject().value(u"currentA").toDouble(), 7.5);
        QCOMPARE(wires[0].toObject().value(u"currentSource").toString(), u"fuse F3"_s);
        QVERIFY(!wires[1].toObject().contains(u"currentA"));
        QVERIFY(!wires[1].toObject().contains(u"currentSource"));

        // A file without modules has none, and writes no "modules" key.
        Harness plain = sampleHarness();
        plain.modules.clear();
        QVERIFY(io::writeTbhFile(file, plain, nullptr));
        QVERIFY(!QJsonDocument::fromJson(readRaw(file).at(QString(io::kHarnessEntry))).object().contains(u"modules"));
    }

    void vehiclePlacementIsWrittenOnlyWhenSet()
    {
        Harness original = sampleHarness();
        original.layoutNodes[0].vehiclePos = vehicle::Vec3{1200.5, -310, 640};
        original.layoutNodes[2].vehiclePos = vehicle::Vec3{2400, 0, 700};
        original.layoutSegments[0].vehiclePath = {{1300, -300, 600}, {1800, -200, 590.25}};
        original.layoutSegments[0].grommetPanels = {u"firewall"_s};
        const QString file = path(u"vehicle.tbh"_s);
        QString error;
        QVERIFY2(io::writeTbhFile(file, original, &error), qPrintable(error));
        const QJsonObject layout = QJsonDocument::fromJson(readRaw(file).at(QString(io::kLayoutEntry))).object();
        const QJsonArray nodes = layout.value(u"nodes").toArray();
        QCOMPARE(nodes[0].toObject().value(u"vehicle").toArray(), (QJsonArray{1200.5, -310, 640}));
        QVERIFY(!nodes[1].toObject().contains(u"vehicle"));
        const QJsonArray segments = layout.value(u"segments").toArray();
        QCOMPARE(segments[0].toObject().value(u"vehiclePath").toArray().size(), 2);
        QCOMPARE(segments[0].toObject().value(u"grommetPanels").toArray(), (QJsonArray{u"firewall"_s}));
        QVERIFY(!segments[1].toObject().contains(u"vehiclePath"));
        QVERIFY(!segments[1].toObject().contains(u"grommetPanels"));

        QVERIFY(!layout.contains(u"components")); // none: not written

        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        QVERIFY(loaded->layoutNodes == original.layoutNodes);
        QVERIFY(loaded->layoutSegments == original.layoutSegments);

        // Components: one placed, one not (its place is not written).
        Component ecu;
        ecu.id = u"cmp-ecu"_s;
        ecu.name = u"ECU"_s;
        ecu.partNumber = u"PN-ECU"_s;
        ecu.sizeMm = {200, 150, 40.5};
        ecu.sizeSource = u"test value"_s;
        ecu.manufacturer = u"Maker"_s;
        ecu.flangeLengthMm = 182;
        ecu.mountingNotes = u"keep dry"_s;
        ComponentPort main;
        main.id = u"p1"_s;
        main.name = u"Main"_s;
        main.face = ComponentFace::OtherSide;
        main.acrossMm = -20.5;
        main.upMm = 3;
        main.positionConfirmed = true;
        main.connectorId = u"c-ecu"_s;
        ComponentPort map;
        map.id = u"p2"_s;
        map.name = u"MAP"_s;
        map.kind = PortKind::Vacuum; // face and spot not known
        ecu.ports = {main, map};
        ecu.vehiclePos = vehicle::Vec3{1100, -300, 700};
        ecu.up = {-1, 0, 0};
        ecu.turnDeg = 90;
        Component spare;
        spare.id = u"cmp-spare"_s;
        spare.name = u"Spare box"_s;
        spare.sizeMm = {50, 50, 50};
        spare.sizeConfirmed = true;
        original.components = {ecu, spare};
        QVERIFY2(io::writeTbhFile(file, original, &error), qPrintable(error));
        const QJsonArray components = QJsonDocument::fromJson(readRaw(file).at(QString(io::kLayoutEntry)))
                                          .object()
                                          .value(u"components")
                                          .toArray();
        QCOMPARE(components.size(), 2);
        const QJsonArray ports = components[0].toObject().value(u"ports").toArray();
        QCOMPARE(ports[0].toObject().value(u"face").toString(), u"otherSide"_s);
        QCOMPARE(ports[0].toObject().value(u"acrossMm").toDouble(), -20.5);
        QCOMPARE(ports[1].toObject().value(u"kind").toString(), u"vacuum"_s);
        QVERIFY(!ports[1].toObject().contains(u"face") && !ports[1].toObject().contains(u"acrossMm"));
        QVERIFY(!components[0].toObject().contains(u"sizeConfirmed"));
        QVERIFY(components[1].toObject().value(u"sizeConfirmed").toBool());
        QVERIFY(!components[1].toObject().contains(u"vehicle") && !components[1].toObject().contains(u"up"));
        const auto withComponents = io::readTbhFile(file, &error);
        QVERIFY2(withComponents, qPrintable(error));
        QVERIFY(withComponents->components == original.components);

        // Files from before ports list connectors on one face: each becomes a port there.
        io::ZipEntries entries = readRaw(file);
        QJsonObject layout2 = QJsonDocument::fromJson(entries.at(QString(io::kLayoutEntry))).object();
        QJsonArray list = layout2.value(u"components").toArray();
        QJsonObject old = list[0].toObject();
        old.remove(u"ports");
        old[u"connectorIds"] = QJsonArray{u"c-ecu"_s, u"c-sensor"_s};
        old[u"connectorFace"] = u"top"_s;
        list[0] = old;
        layout2[u"components"] = list;
        entries[QString(io::kLayoutEntry)] = toBytes(layout2);
        writeRaw(file, entries);
        const auto legacy = io::readTbhFile(file, &error);
        QVERIFY2(legacy, qPrintable(error));
        QCOMPARE(legacy->components[0].ports.size(), size_t(2));
        QCOMPARE(legacy->components[0].ports[1].connectorId, u"c-sensor"_s);
        QCOMPARE(*legacy->components[0].ports[1].face, ComponentFace::Top);

        // A position that is not three numbers is refused, naming where.
        const QString bad = readErrorAfter([](io::ZipEntries &entries) {
            QJsonObject layout = QJsonDocument::fromJson(entries.at(QString(io::kLayoutEntry))).object();
            QJsonArray nodes = layout.value(u"nodes").toArray();
            QJsonObject n = nodes[0].toObject();
            n[u"vehicle"] = QJsonArray{1, 2};
            nodes[0] = n;
            layout[u"nodes"] = nodes;
            entries[QString(io::kLayoutEntry)] = toBytes(layout);
        });
        QVERIFY2(bad.contains(u"vehicle"_s) && bad.contains(u"[x, y, z]"_s), qPrintable(bad));
    }

    void manifestContents()
    {
        const QString file = path(u"manifest.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        const io::ZipEntries entries = readRaw(file);
        const QJsonObject manifest =
            QJsonDocument::fromJson(entries.at(QString(io::kManifestEntry))).object();
        QCOMPARE(manifest.value(u"schemaVersion").toInt(), io::kSchemaVersion);
        QCOMPARE(manifest.value(u"appVersion").toString(), QStringLiteral(TBH_APP_VERSION));
        QCOMPARE(manifest.value(u"createdAt").toString(), u"2026-01-02T03:04:05.678Z"_s);
        QVERIFY(QDateTime::fromString(manifest.value(u"modifiedAt").toString(), Qt::ISODateWithMs)
                    .isValid());
    }

    void missingCreatedAtIsFilledOnSave()
    {
        Harness h = sampleHarness();
        h.createdAt = {};
        const QString file = path(u"created.tbh"_s);
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        const auto loaded = io::readTbhFile(file, nullptr);
        QVERIFY(loaded);
        QVERIFY(loaded->createdAt.isValid());
    }

    void serializationIsStable()
    {
        // Same model -> identical bytes; read + re-serialize -> identical bytes.
        const Harness h = sampleHarness();
        const io::ZipEntries first = io::serializeHarness(h);
        QVERIFY(first == io::serializeHarness(h));
        const auto reread = io::deserializeHarness(first, nullptr);
        QVERIFY(reread);
        QVERIFY(io::serializeHarness(*reread) == first);
    }

    void unknownKeysAndEntriesArePreserved()
    {
        const QString file = path(u"unknown.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        io::ZipEntries entries = readRaw(file);

        QJsonObject harness = QJsonDocument::fromJson(entries.at(u"harness.json"_s)).object();
        harness[u"futureHarnessKey"] = 42;
        entries[u"harness.json"_s] = toBytes(harness);

        QJsonArray connectors = QJsonDocument::fromJson(entries.at(u"connectors.json"_s)).array();
        QJsonObject ecu = connectors[0].toObject();
        ecu[u"futureConnectorKey"] = u"x"_s;
        QJsonArray pins = ecu[u"pins"].toArray();
        QJsonObject pin = pins[0].toObject();
        pin[u"futurePinKey"] = true;
        pins[0] = pin;
        ecu[u"pins"] = pins;
        connectors[0] = ecu;
        entries[u"connectors.json"_s] = toBytes(connectors);
        entries[u"future/thing.bin"_s] = QByteArrayLiteral("\x00\x01\x02");
        writeRaw(file, entries);

        QString error;
        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        QCOMPARE(loaded->extra.value(u"futureHarnessKey").toInt(), 42);
        QCOMPARE(loaded->connectors[0].extra.value(u"futureConnectorKey").toString(), u"x"_s);
        QCOMPARE(loaded->connectors[0].pins[0].extra.value(u"futurePinKey").toBool(), true);

        // Survives a second save.
        QVERIFY(io::writeTbhFile(file, *loaded, nullptr));
        const io::ZipEntries resaved = readRaw(file);
        QVERIFY(resaved.at(u"harness.json"_s).contains("futureHarnessKey"));
        QVERIFY(resaved.at(u"connectors.json"_s).contains("futureConnectorKey"));
        QVERIFY(resaved.at(u"connectors.json"_s).contains("futurePinKey"));
        QCOMPARE(resaved.at(u"future/thing.bin"_s), QByteArrayLiteral("\x00\x01\x02"));
        QCOMPARE(resaved.at(u"future.json"_s), QByteArrayLiteral("{\"future\": true}\n"));
    }

    void newerSchemaIsRejected()
    {
        const QString error = readErrorAfter([](io::ZipEntries &e) {
            e[QString(io::kManifestEntry)] = toBytes(QJsonObject{{u"schemaVersion"_s, 99}});
        });
        QVERIFY(error.contains(u"99"));
    }

    void invalidSchemaVersionIsRejected()
    {
        QVERIFY(!readErrorAfter([](io::ZipEntries &e) {
                     e[QString(io::kManifestEntry)] = toBytes(QJsonObject{{u"schemaVersion"_s, 0}});
                 }).isEmpty());
        QVERIFY(!readErrorAfter([](io::ZipEntries &e) {
                     e[QString(io::kManifestEntry)] = QByteArrayLiteral("{}");
                 }).isEmpty());
    }

    void missingManifestIsRejected()
    {
        QVERIFY(!readErrorAfter([](io::ZipEntries &e) { e.erase(QString(io::kManifestEntry)); })
                     .isEmpty());
    }

    void notAZipIsRejected()
    {
        const QString file = path(u"garbage.tbh"_s);
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("definitely not a zip file");
        f.close();
        QString error;
        QVERIFY(!io::readTbhFile(file, &error));
        QVERIFY(!error.isEmpty());
    }

    void missingFileIsRejected()
    {
        QString error;
        QVERIFY(!io::readTbhFile(path(u"does-not-exist.tbh"_s), &error));
        QVERIFY(!error.isEmpty());
    }

    void invalidJsonIsRejected()
    {
        const QString error = readErrorAfter(
            [](io::ZipEntries &e) { e[u"wires.json"_s] = QByteArrayLiteral("[{"); });
        QVERIFY(error.contains(u"wires.json"));
    }

    void wrongFieldTypeReportsLocation()
    {
        const QString error = readErrorAfter([](io::ZipEntries &e) {
            QJsonArray connectors = QJsonDocument::fromJson(e.at(u"connectors.json"_s)).array();
            QJsonObject c = connectors[1].toObject();
            QJsonArray pins = c[u"pins"].toArray();
            QJsonObject p = pins[0].toObject();
            p[u"label"] = 7;
            pins[0] = p;
            c[u"pins"] = pins;
            connectors[1] = c;
            e[u"connectors.json"_s] = toBytes(connectors);
        });
        QVERIFY2(error.contains(u"connectors[1].pins[0]") && error.contains(u"label"),
                 qPrintable(error));
    }

    void danglingReferencesAreRejected()
    {
        auto withWire = [this](auto edit) {
            return readErrorAfter([&](io::ZipEntries &e) {
                QJsonArray wires = QJsonDocument::fromJson(e.at(u"wires.json"_s)).array();
                QJsonObject w = wires[0].toObject();
                edit(w);
                wires[0] = w;
                e[u"wires.json"_s] = toBytes(wires);
            });
        };
        QVERIFY(withWire([](QJsonObject &w) {
                    w[u"endA"] = QJsonObject{{u"type"_s, u"pin"_s},
                                             {u"connectorId"_s, u"nope"_s},
                                             {u"pinId"_s, u"ecu-p1"_s}};
                }).contains(u"nope"));
        QVERIFY(withWire([](QJsonObject &w) {
                    w[u"endA"] = QJsonObject{{u"type"_s, u"pin"_s},
                                             {u"connectorId"_s, u"c-ecu"_s},
                                             {u"pinId"_s, u"nope"_s}};
                }).contains(u"nope"));
        QVERIFY(withWire([](QJsonObject &w) {
                    w[u"endB"] = QJsonObject{{u"type"_s, u"splice"_s}, {u"spliceId"_s, u"nope"_s}};
                }).contains(u"nope"));
        QVERIFY(withWire([](QJsonObject &w) {
                    w[u"endB"] = QJsonObject{{u"type"_s, u"free"_s}, {u"freeEndId"_s, u"nope"_s}};
                }).contains(u"nope"));
        QVERIFY(withWire([](QJsonObject &w) {
                    w[u"routeSegmentIds"] = QJsonArray{u"nope"_s};
                }).contains(u"nope"));
        // An accessory on a missing segment.
        QVERIFY(readErrorAfter([](io::ZipEntries &e) {
                    QJsonObject layout = QJsonDocument::fromJson(e.at(u"layout.json"_s)).object();
                    QJsonArray accessories = layout[u"accessories"].toArray();
                    QJsonObject a = accessories[0].toObject();
                    a[u"segmentId"] = u"nope"_s;
                    accessories[0] = a;
                    layout[u"accessories"] = accessories;
                    e[u"layout.json"_s] = toBytes(layout);
                }).contains(u"acc1"));
    }

    // Cables must name at least two existing wires, each once; a shield wire belongs to one
    // cable and is never a conductor.
    void cablesAreCheckedOnLoad()
    {
        auto withCables = [this](auto edit) {
            return readErrorAfter([&](io::ZipEntries &e) {
                QJsonArray cables = QJsonDocument::fromJson(e.at(u"cables.json"_s)).array();
                edit(cables);
                e[u"cables.json"_s] = toBytes(cables);
            });
        };
        auto withFirst = [&](auto edit) {
            return withCables([&](QJsonArray &cables) {
                QJsonObject c = cables[0].toObject();
                edit(c);
                cables[0] = c;
            });
        };
        QVERIFY(withFirst([](QJsonObject &c) { c[u"wireIds"] = QJsonArray{u"w1"_s, u"nope"_s}; }).contains(u"nope"));
        QVERIFY(withFirst([](QJsonObject &c) { c[u"wireIds"] = QJsonArray{u"w1"_s}; }).contains(u"cb1"));
        QVERIFY(withFirst([](QJsonObject &c) { c[u"wireIds"] = QJsonArray{u"w1"_s, u"w1"_s}; }).contains(u"w1"));
        QVERIFY(withFirst([](QJsonObject &c) { c[u"shieldWireId"] = u"nope"_s; }).contains(u"nope"));
        QVERIFY(withFirst([](QJsonObject &c) { c[u"jacketOdMm"] = 0; }).contains(u"cb1"));
        // The shield as a conductor of another cable.
        QVERIFY(withCables([](QJsonArray &cables) {
                    QJsonObject other = cables[0].toObject();
                    other[u"id"] = u"cb2"_s;
                    other[u"wireIds"] = QJsonArray{u"w1"_s, u"w3"_s};
                    other[u"shieldWireId"] = QString();
                    cables.append(other);
                }).contains(u"w3"));
        // The same shield on two cables.
        QVERIFY(withCables([](QJsonArray &cables) {
                    QJsonObject other = cables[0].toObject();
                    other[u"id"] = u"cb2"_s;
                    cables.append(other);
                }).contains(u"w3"));
        // A wire in two cables as a conductor is fine (two pairs under one shield).
        QVERIFY(withCables([](QJsonArray &cables) {
                    QJsonObject other = cables[0].toObject();
                    other[u"id"] = u"cb2"_s;
                    other[u"shieldWireId"] = QString();
                    cables.append(other);
                }).isEmpty());
    }

    // Schema 3 had no cables.json and wrote "conductorKind": "single" on wires. Such a file
    // opens with no cables, and the retired key is not carried along as an unknown field.
    void schemaV3OpensWithoutCables()
    {
        const QString file = path(u"v3.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        io::ZipEntries e = readRaw(file);
        QJsonObject manifest = QJsonDocument::fromJson(e.at(u"manifest.json"_s)).object();
        manifest[u"schemaVersion"] = 3;
        e[u"manifest.json"_s] = toBytes(manifest);
        e.erase(u"cables.json"_s);
        QJsonArray wires = QJsonDocument::fromJson(e.at(u"wires.json"_s)).array();
        for (qsizetype i = 0; i < wires.size(); ++i) {
            QJsonObject wire = wires[i].toObject();
            wire[u"conductorKind"] = u"single"_s;
            wires[i] = wire;
        }
        e[u"wires.json"_s] = toBytes(wires);
        writeRaw(file, e);

        QString error;
        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        QVERIFY(loaded->cables.empty());
        QVERIFY(!loaded->wires[0].extra.contains(u"conductorKind"));
        const io::ZipEntries saved = io::serializeHarness(*loaded);
        QVERIFY(!saved.at(u"wires.json"_s).contains("conductorKind"));
    }

    // Schema 2 had no plug part number: a cavity plug's part number was typed in the seal
    // column. Opening such a file moves it to plugPartNumber; other pins keep their seals.
    // Schema 2 wires had no circuit id; they are numbered C001 upwards.
    void schemaV2PlugsAndCircuitIdsAreMigrated()
    {
        const QString file = path(u"v2.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        io::ZipEntries e = readRaw(file);
        QJsonObject manifest = QJsonDocument::fromJson(e.at(u"manifest.json"_s)).object();
        manifest[u"schemaVersion"] = 2;
        e[u"manifest.json"_s] = toBytes(manifest);
        QJsonArray connectors = QJsonDocument::fromJson(e.at(u"connectors.json"_s)).array();
        QJsonObject ecu = connectors[0].toObject();
        QJsonArray pins = ecu[u"pins"].toArray();
        for (qsizetype i = 0; i < pins.size(); ++i) {
            QJsonObject pin = pins[i].toObject();
            pin.remove(u"plugPartNumber");
            if (i == 2)
                pin[u"sealPartNumber"] = u"PLUG-1"_s; // plug pin (isCavityPlug)
            pins[i] = pin;
        }
        ecu[u"pins"] = pins;
        connectors[0] = ecu;
        e[u"connectors.json"_s] = toBytes(connectors);
        QJsonArray wires = QJsonDocument::fromJson(e.at(u"wires.json"_s)).array();
        for (qsizetype i = 0; i < wires.size(); ++i) {
            QJsonObject wire = wires[i].toObject();
            wire.remove(u"circuitId");
            wires[i] = wire;
        }
        e[u"wires.json"_s] = toBytes(wires);
        writeRaw(file, e);

        QString error;
        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        const Connector &c = loaded->connectors[0];
        QVERIFY(c.pins[2].isCavityPlug);
        QCOMPARE(c.pins[2].plugPartNumber, u"PLUG-1"_s);
        QVERIFY(c.pins[2].sealPartNumber.isEmpty());
        // Schema 3 also numbers the wires in file order.
        QVERIFY(loaded->wires.size() >= 2);
        QCOMPARE(loaded->wires[0].circuitId, u"C001"_s);
        QCOMPARE(loaded->wires[1].circuitId, u"C002"_s);
        // The sensor's ordinary pin keeps its seal.
        QCOMPARE(loaded->connectors[1].pins[0].sealPartNumber, u"SEAL-1"_s);
        QVERIFY(loaded->connectors[1].pins[0].plugPartNumber.isEmpty());
    }

    // Schema 1 kept free ends inside wires.json; opening such a file moves each into
    // freeEnds.json with its schematic placement and layout node.
    void schemaV1FreeEndsAreMigrated()
    {
        const QString file = path(u"v1.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        io::ZipEntries e = readRaw(file);
        QJsonObject manifest = QJsonDocument::fromJson(e.at(u"manifest.json"_s)).object();
        manifest[u"schemaVersion"] = 1;
        e[u"manifest.json"_s] = toBytes(manifest);
        e.erase(u"freeEnds.json"_s);
        QJsonArray wires = QJsonDocument::fromJson(e.at(u"wires.json"_s)).array();
        QJsonObject w3 = wires[2].toObject();
        w3[u"endB"] = QJsonObject{{u"type"_s, u"free"_s},
                                  {u"kind"_s, u"ringTerminal"_s},
                                  {u"terminalPartNumber"_s, u"RING-M6"_s},
                                  {u"label"_s, u"GND"_s}};
        wires[2] = w3;
        e[u"wires.json"_s] = toBytes(wires);
        QJsonObject schematic = QJsonDocument::fromJson(e.at(u"schematic.json"_s)).object();
        QJsonObject placements = schematic[u"placements"].toObject();
        placements[u"w3/b"] = placements.take(u"fe-ring");
        schematic[u"placements"] = placements;
        e[u"schematic.json"_s] = toBytes(schematic);
        QJsonObject layout = QJsonDocument::fromJson(e.at(u"layout.json"_s)).object();
        QJsonArray nodes = layout[u"nodes"].toArray();
        nodes.append(QJsonObject{{u"id"_s, u"n5"_s}, {u"type"_s, u"eyelet"_s}, {u"refId"_s, u"w3/b"_s},
                                 {u"position"_s, QJsonObject{{u"x"_s, 0}, {u"y"_s, 0}}}});
        layout[u"nodes"] = nodes;
        e[u"layout.json"_s] = toBytes(layout);
        writeRaw(file, e);

        QString error;
        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        QCOMPARE(loaded->freeEnds.size(), size_t(1));
        const FreeEnd &ring = loaded->freeEnds[0];
        QCOMPARE(ring.kind, FreeEndKind::RingTerminal);
        QCOMPARE(ring.label, u"GND"_s);
        QCOMPARE(ring.terminalPartNumber, u"RING-M6"_s);
        QCOMPARE(std::get<FreeEndRef>(loaded->wires[2].endB).freeEndId, ring.id);
        QCOMPARE(loaded->schematic.placements.at(ring.id).position, QPointF(400, 0));
        QCOMPARE(loaded->layoutNodes.back().refId, ring.id);
    }

    void duplicateIdsAreRejected()
    {
        const QString error = readErrorAfter([](io::ZipEntries &e) {
            QJsonArray splices = QJsonDocument::fromJson(e.at(u"splices.json"_s)).array();
            splices.append(splices[0]);
            e[u"splices.json"_s] = toBytes(splices);
        });
        QVERIFY2(error.contains(u"sp1"), qPrintable(error));
    }

    // Files written before curved segments and notes still load: straight, no notes.
    void layoutWithoutBendsOrNotesLoads()
    {
        const QString file = path(u"old-layout.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        io::ZipEntries entries = readRaw(file);
        QJsonObject layout = QJsonDocument::fromJson(entries.at(u"layout.json"_s)).object();
        layout.remove(u"notes"_s);
        QJsonArray segments = layout[u"segments"].toArray();
        QJsonObject seg3 = segments[2].toObject();
        QVERIFY(seg3.contains(u"bend"_s));
        seg3.remove(u"bend"_s);
        segments[2] = seg3;
        layout[u"segments"] = segments;
        entries[u"layout.json"_s] = QJsonDocument(layout).toJson();
        QJsonObject schematic = QJsonDocument::fromJson(entries.at(u"schematic.json"_s)).object();
        schematic.remove(u"notes"_s);
        entries[u"schematic.json"_s] = QJsonDocument(schematic).toJson();
        writeRaw(file, entries);
        QString error;
        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error));
        QVERIFY(loaded->notes.empty());
        QVERIFY(!loaded->layoutSegments[2].bend);
    }

    // Each canvas file holds its own notes; the canvas comes from the file.
    void notesAreSavedWithTheirCanvas()
    {
        const io::ZipEntries entries = io::serializeHarness(sampleHarness());
        const QJsonArray layoutNotes =
            QJsonDocument::fromJson(entries.at(u"layout.json"_s)).object()[u"notes"].toArray();
        const QJsonArray schematicNotes =
            QJsonDocument::fromJson(entries.at(u"schematic.json"_s)).object()[u"notes"].toArray();
        QCOMPARE(layoutNotes.size(), 1);
        QCOMPARE(layoutNotes[0].toObject()[u"id"].toString(), u"note1"_s);
        QCOMPARE(schematicNotes.size(), 1);
        QCOMPARE(schematicNotes[0].toObject()[u"id"].toString(), u"note2"_s);
        QVERIFY(!schematicNotes[0].toObject().contains(u"canvas"_s));
        const auto loaded = io::deserializeHarness(entries, nullptr);
        QVERIFY(loaded);
        QCOMPARE(loaded->notes[1].canvas, NoteCanvas::Schematic);
    }

    void schematicSymbolsAreWrittenOnlyWhenSet()
    {
        // Sample: ring terminal fe-ring is a ground, cut end fe-cut has no symbol, splice sp1
        // is a power point.
        const io::ZipEntries entries = io::serializeHarness(sampleHarness());
        const QJsonArray freeEnds = QJsonDocument::fromJson(entries.at(u"freeEnds.json"_s)).array();
        QCOMPARE(freeEnds[0].toObject()[u"symbol"].toString(), u"ground"_s);
        QVERIFY(!freeEnds[1].toObject().contains(u"symbol"_s));
        const QJsonArray splices = QJsonDocument::fromJson(entries.at(u"splices.json"_s)).array();
        QCOMPARE(splices[0].toObject()[u"symbol"].toString(), u"power"_s);

        // An unknown symbol is an error, not silently dropped.
        const QString error = readErrorAfter([](io::ZipEntries &e) {
            QJsonArray array = QJsonDocument::fromJson(e[u"freeEnds.json"_s]).array();
            QJsonObject end = array[0].toObject();
            end[u"symbol"] = u"lightning"_s;
            array[0] = end;
            e[u"freeEnds.json"_s] = QJsonDocument(array).toJson();
        });
        QVERIFY2(error.contains(u"lightning"_s), qPrintable(error));
    }

    void outlinesRoundTrip()
    {
        // A schematic note with a frame (an assembly outline) keeps its size; a plain note
        // writes no "frame".
        Harness h = sampleHarness();
        h.notes.push_back(Note{u"outline"_s, NoteCanvas::Schematic, u"Steering wheel"_s, QPointF(20, 40), {},
                               QSizeF(320.5, 180), {}});
        const io::ZipEntries entries = io::serializeHarness(h);
        const QJsonArray notes =
            QJsonDocument::fromJson(entries.at(u"schematic.json"_s)).object()[u"notes"].toArray();
        QCOMPARE(notes.size(), 2);
        QVERIFY(!notes[0].toObject().contains(u"frame"_s));
        const QJsonObject frame = notes[1].toObject()[u"frame"].toObject();
        QCOMPARE(frame[u"width"].toDouble(), 320.5);
        QCOMPARE(frame[u"height"].toDouble(), 180.0);
        const auto loaded = io::deserializeHarness(entries, nullptr);
        QVERIFY(loaded);
        QVERIFY(loaded->notes == h.notes);

        // A zero-size outline is rejected.
        io::ZipEntries broken = entries;
        QJsonObject schematic = QJsonDocument::fromJson(broken.at(u"schematic.json"_s)).object();
        QJsonArray edited = schematic[u"notes"].toArray();
        QJsonObject outline = edited[1].toObject();
        outline[u"frame"] = QJsonObject{{u"width"_s, 0}, {u"height"_s, 10}};
        edited[1] = outline;
        schematic[u"notes"] = edited;
        broken[u"schematic.json"_s] = QJsonDocument(schematic).toJson();
        QString error;
        QVERIFY(!io::deserializeHarness(broken, &error));
        QVERIFY2(error.contains(u"outline"_s), qPrintable(error));
    }

    void malformedBendAndDuplicateNotesAreRejected()
    {
        QString error = readErrorAfter([](io::ZipEntries &e) {
            QJsonObject layout = QJsonDocument::fromJson(e.at(u"layout.json"_s)).object();
            QJsonArray segments = layout[u"segments"].toArray();
            QJsonObject seg3 = segments[2].toObject();
            seg3[u"bend"] = QJsonObject{{u"x"_s, 0.5}}; // "y" missing
            segments[2] = seg3;
            layout[u"segments"] = segments;
            e[u"layout.json"_s] = QJsonDocument(layout).toJson();
        });
        QVERIFY2(error.contains(u"bend") && error.contains(u"\"y\""), qPrintable(error));
        error = readErrorAfter([](io::ZipEntries &e) {
            QJsonObject layout = QJsonDocument::fromJson(e.at(u"layout.json"_s)).object();
            QJsonArray notes = layout[u"notes"].toArray();
            notes.append(notes[0]);
            layout[u"notes"] = notes;
            e[u"layout.json"_s] = QJsonDocument(layout).toJson();
        });
        QVERIFY2(error.contains(u"note1"), qPrintable(error));
    }

    void pinCountLimits()
    {
        Harness h = sampleHarness();
        h.wires.clear();
        h.cables.clear();
        h.connectors[0].pins.clear();
        const QString file = path(u"pins.tbh"_s);
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        QString error;
        QVERIFY(!io::readTbhFile(file, &error)); // 0 pins

        for (int i = 0; i < kMaxPins; ++i)
            h.connectors[0].pins.push_back(Pin{newId(), QString::number(i + 1), {}, {}, {}, false, {}, {}});
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        const auto loaded = io::readTbhFile(file, &error);
        QVERIFY2(loaded, qPrintable(error)); // 999 pins
        QCOMPARE(loaded->connectors[0].pins.size(), size_t(kMaxPins));

        h.connectors[0].pins.push_back(Pin{newId(), u"1000"_s, {}, {}, {}, false, {}, {}});
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        QVERIFY(!io::readTbhFile(file, &error)); // 1000 pins
    }

    void everyUnitRoundTrips()
    {
        const QString file = path(u"units.tbh"_s);
        for (Units units : {Units::Inches, Units::Millimeters, Units::Centimeters}) {
            Harness h = sampleHarness();
            h.info.units = units;
            QVERIFY(io::writeTbhFile(file, h, nullptr));
            QCOMPARE(io::readTbhFile(file, nullptr)->info.units, units);
        }
        QVERIFY(readErrorAfter([](io::ZipEntries &e) {
                    QJsonObject harness = QJsonDocument::fromJson(e.at(u"harness.json"_s)).object();
                    harness[u"units"] = u"ft"_s;
                    e[u"harness.json"_s] = toBytes(harness);
                }).contains(u"ft"));
    }

    void layoutNodeReferences()
    {
        // An eyelet node references a free end by id.
        Harness h = sampleHarness();
        h.layoutNodes.push_back(LayoutNode{u"n5"_s, LayoutNodeType::Eyelet, u"fe-ring"_s, QPointF(), {}});
        QString error;
        QVERIFY2(io::deserializeHarness(io::serializeHarness(h), &error), qPrintable(error));

        Harness notFreeEnd = h; // a splice id on an eyelet node
        notFreeEnd.layoutNodes.back().refId = u"sp1"_s;
        QVERIFY(!io::deserializeHarness(io::serializeHarness(notFreeEnd), &error));

        Harness duplicate = h; // two nodes for one connector
        duplicate.layoutNodes.push_back(LayoutNode{u"n6"_s, LayoutNodeType::Connector, u"c-ecu"_s, QPointF(), {}});
        QVERIFY(!io::deserializeHarness(io::serializeHarness(duplicate), &error));
        QVERIFY(error.contains(u"c-ecu"));

        Harness wrongType = h; // a connector id on a splice node
        wrongType.layoutNodes.back() = LayoutNode{u"n5"_s, LayoutNodeType::Splice, u"c-sensor"_s, QPointF(), {}};
        QVERIFY(!io::deserializeHarness(io::serializeHarness(wrongType), &error));
    }

    void sharedSplicesAtOnePoint()
    {
        // Splice node n4 (sp1) also holds sp2, side by side in the loom.
        Harness h = sampleHarness();
        h.splices.push_back(Splice{u"sp2"_s, u"S2"_s, {}, {}});
        h.layoutNodes[3].sharedRefIds = {u"sp2"_s};
        QString error;
        const auto loaded = io::deserializeHarness(io::serializeHarness(h), &error);
        QVERIFY2(loaded, qPrintable(error));
        QVERIFY(loaded->layoutNodes == h.layoutNodes);
        // Written only when present, so files without it are unchanged.
        QVERIFY(!io::serializeHarness(sampleHarness()).at(u"layout.json"_s).contains("sharedRefIds"));

        Harness missing = h; // no such splice
        missing.layoutNodes[3].sharedRefIds = {u"gone"_s};
        QVERIFY(!io::deserializeHarness(io::serializeHarness(missing), &error));
        QVERIFY(error.contains(u"gone"));

        Harness twice = h; // sp1 is already the node's own splice
        twice.layoutNodes[3].sharedRefIds = {u"sp1"_s};
        QVERIFY(!io::deserializeHarness(io::serializeHarness(twice), &error));

        Harness notSplice = h; // only splice nodes share
        notSplice.layoutNodes[1].sharedRefIds = {u"sp2"_s};
        notSplice.layoutNodes[3].sharedRefIds.clear();
        QVERIFY(!io::deserializeHarness(io::serializeHarness(notSplice), &error));

        // Files from before v0.1.1 name the list sharedSpliceIds.
        auto legacy = io::serializeHarness(h);
        legacy[u"layout.json"_s].replace("sharedRefIds", "sharedSpliceIds");
        const auto old = io::deserializeHarness(legacy, &error);
        QVERIFY2(old, qPrintable(error));
        QVERIFY(old->layoutNodes == h.layoutNodes);
    }

    void cutEndsShareOnePoint()
    {
        // Both cut ends of a cut sit at one point: a free end node holding the other too.
        Harness h = sampleHarness();
        h.freeEnds.push_back(FreeEnd{u"fe-cut2"_s, FreeEndKind::Cut, {}, {}, {}});
        h.freeEnds[1].pairedCutId = u"fe-cut2"_s; // the two ends of one cut know each other
        h.freeEnds[2].pairedCutId = u"fe-cut"_s;
        LayoutNode cut{u"n9"_s, LayoutNodeType::FlyingLead, u"fe-cut"_s, QPointF(10, 10), {}};
        cut.sharedRefIds = {u"fe-cut2"_s};
        h.layoutNodes.push_back(cut);
        QString error;
        const io::ZipEntries entries = io::serializeHarness(h);
        const QJsonArray freeEnds = QJsonDocument::fromJson(entries.at(u"freeEnds.json"_s)).array();
        QVERIFY(!freeEnds[0].toObject().contains(u"pairedCutId"_s)); // written only when set
        QCOMPARE(freeEnds[1].toObject()[u"pairedCutId"].toString(), u"fe-cut2"_s);
        const auto loaded = io::deserializeHarness(entries, &error);
        QVERIFY2(loaded, qPrintable(error));
        QVERIFY(loaded->layoutNodes == h.layoutNodes);
        QVERIFY(loaded->freeEnds == h.freeEnds);

        Harness dangling = h; // paired with a free end that is not there
        dangling.freeEnds[2].pairedCutId = u"nope"_s;
        QVERIFY(!io::deserializeHarness(io::serializeHarness(dangling), &error));
        QVERIFY2(error.contains(u"nope"_s), qPrintable(error));

        Harness unassigned = h; // the node must hold an item of its own
        unassigned.layoutNodes.back().refId.clear();
        QVERIFY(!io::deserializeHarness(io::serializeHarness(unassigned), &error));
    }

    void orphanPlacementsAreDropped()
    {
        Harness h = sampleHarness();
        h.schematic.placements[u"gone"_s] = SchematicPlacement{};
        h.schematic.placements[u"w1/a"_s] = SchematicPlacement{}; // old-style free-end key
        h.schematic.placements[u"gone-wire"_s] = SchematicPlacement{QPointF(100, 0), false, 0, {}};
        // A dragged wire route (keyed by an existing wire id) is kept.
        h.schematic.placements[u"w1"_s] = SchematicPlacement{QPointF(250, 0), false, 0, {}};
        const QString file = path(u"orphans.tbh"_s);
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        const auto loaded = io::readTbhFile(file, nullptr);
        QVERIFY(loaded);
        Schematic expected = sampleHarness().schematic;
        expected.placements[u"w1"_s] = SchematicPlacement{QPointF(250, 0), false, 0, {}};
        QVERIFY(loaded->schematic == expected);
    }

    void sheetsRoundTrip()
    {
        Harness h = sampleHarness();
        h.schematic.sheets = {SchematicSheet{u"engine"_s, u"Engine"_s, {}}, SchematicSheet{u"dash"_s, {}, {}}};
        h.schematic.placements[u"c-ecu"_s].sheetId = u"dash"_s;
        h.schematic.placements[u"c-ecu"_s].alsoOn[u"engine"_s] = QPointF(-20, 30.5); // shared ECU
        h.schematic.placements[Schematic::wireSheetKey(u"w1"_s)] = SchematicPlacement{{}, false, 0, u"engine"_s, {}, {}};
        h.notes[1].sheetId = u"dash"_s;
        const QString file = path(u"sheets.tbh"_s);
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        const io::ZipEntries entries = readRaw(file);
        const QJsonObject schematic = QJsonDocument::fromJson(entries.at(u"schematic.json"_s)).object();
        QCOMPARE(schematic[u"sheets"].toArray().size(), 2);
        QCOMPARE(schematic[u"placements"][u"c-ecu"][u"sheet"].toString(), u"dash"_s);
        QVERIFY(!schematic[u"placements"][u"sp1"].toObject().contains(u"sheet")); // empty: not written
        QCOMPARE(schematic[u"notes"][0][u"sheet"].toString(), u"dash"_s);
        QCOMPARE(schematic[u"placements"][u"c-ecu"][u"alsoOn"][u"engine"][u"y"].toDouble(), 30.5);

        const auto loaded = io::readTbhFile(file, nullptr);
        QVERIFY(loaded);
        QVERIFY(*loaded == h);
        QCOMPARE(loaded->schematic.sheetOf(u"c-ecu"_s), u"dash"_s);
        QCOMPARE(loaded->schematic.sheetOf(u"sp1"_s), u"engine"_s);    // empty id: first sheet
        QCOMPARE(loaded->schematic.sheetOf(u"missing"_s), u"engine"_s); // no placement: first sheet
        QCOMPARE(loaded->schematic.sheetIndex(u"dash"_s), 1);
        QCOMPARE(loaded->schematic.sheetsOf(u"c-ecu"_s), (std::vector<QString>{u"engine"_s, u"dash"_s}));
        QCOMPARE(loaded->schematic.positionOn(u"c-ecu"_s, u"engine"_s), std::optional(QPointF(-20, 30.5)));
        QVERIFY(loaded->schematic.isOnSheet(u"sp1"_s, u"engine"_s));
        QVERIFY(!loaded->schematic.isOnSheet(u"sp1"_s, u"dash"_s));
    }

    void fileWithoutSheetsHasOneSheet()
    {
        // Files from before sheets: schematic.json has no "sheets" and placements no "sheet".
        const QString file = path(u"nosheets.tbh"_s);
        QVERIFY(io::writeTbhFile(file, sampleHarness(), nullptr));
        io::ZipEntries entries = readRaw(file);
        QJsonObject schematic = QJsonDocument::fromJson(entries.at(u"schematic.json"_s)).object();
        schematic.remove(u"sheets");
        entries[u"schematic.json"_s] = toBytes(schematic);
        writeRaw(file, entries);
        const auto loaded = io::readTbhFile(file, nullptr);
        QVERIFY(loaded);
        QCOMPARE(loaded->schematic.sheets.size(), size_t(1));
        QCOMPARE(loaded->schematic.sheets[0].id, kDefaultSheetId);
        QCOMPARE(loaded->schematic.sheetOf(u"c-ecu"_s), kDefaultSheetId);
        QVERIFY(*loaded == sampleHarness());
    }

    void unknownSheetIdsMeanFirstSheet()
    {
        Harness h = sampleHarness();
        h.schematic.placements[u"c-ecu"_s].sheetId = u"gone"_s;
        h.schematic.placements[u"c-ecu"_s].alsoOn[u"gone2"_s] = QPointF(1, 1);
        h.schematic.placements[u"c-ecu"_s].alsoOn[kDefaultSheetId] = QPointF(2, 2); // is its home
        h.schematic.placements[Schematic::wireSheetKey(u"w1"_s)] = SchematicPlacement{{}, false, 0, u"gone"_s, {}, {}};
        h.notes[1].sheetId = u"gone"_s;
        const QString file = path(u"unknownsheet.tbh"_s);
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        const auto loaded = io::readTbhFile(file, nullptr);
        QVERIFY(loaded);
        QVERIFY(loaded->schematic.placements.at(u"c-ecu"_s).sheetId.isEmpty());
        QVERIFY(loaded->schematic.placements.at(u"c-ecu"_s).alsoOn.empty());
        QVERIFY(!loaded->schematic.placements.contains(Schematic::wireSheetKey(u"w1"_s)));
        QVERIFY(loaded->notes[1].sheetId.isEmpty());
    }

    void duplicateSheetIdsAreRejected()
    {
        const QString error = readErrorAfter([](io::ZipEntries &entries) {
            QJsonObject schematic = QJsonDocument::fromJson(entries.at(u"schematic.json"_s)).object();
            const QJsonObject sheet{{u"id"_s, u"s"_s}, {u"name"_s, u""_s}};
            schematic[u"sheets"] = QJsonArray{sheet, sheet};
            entries[u"schematic.json"_s] = toBytes(schematic);
        });
        QVERIFY2(error.contains(u"sheet"_s), qPrintable(error));
    }

    void saveOverwritesExistingFile()
    {
        const QString file = path(u"overwrite.tbh"_s);
        Harness h = sampleHarness();
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        h.info.name = u"Second save"_s;
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        QCOMPARE(io::readTbhFile(file, nullptr)->info.name, u"Second save"_s);
    }

    void saveToMissingDirectoryFails()
    {
        QString error;
        QVERIFY(!io::writeTbhFile(path(u"no/such/dir/x.tbh"_s), sampleHarness(), &error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestTbhFile)
#include "tst_tbhfile.moc"
