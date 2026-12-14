// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/Bulkhead.h"
#include "model/ModuleSheets.h"
#include "model/Queries.h"

#include <QTest>

using namespace tbh;
using namespace tbh::calc;
using namespace Qt::StringLiterals;

namespace {

PinPart terminal(const QString &pn, double minAwg, double maxAwg, const QString &size, std::optional<double> amps)
{
    PinPart p;
    p.partNumber = pn;
    p.wireMin = Gauge{minAwg, GaugeSystem::Awg};
    p.wireMax = Gauge{maxAwg, GaugeSystem::Awg};
    p.contactSize = size;
    p.ratedCurrentA = amps;
    return p;
}

ConnectorPart housing(const QString &pn, const QString &family, Gender gender, int cavities, const QString &size,
                      const QString &mate, QStringList terminals, bool panel)
{
    ConnectorPart c;
    c.partNumber = pn;
    c.family = family;
    c.gender = gender;
    for (int i = 1; i <= cavities; ++i)
        c.cavityLabels << QString::number(i);
    c.contactSize = size;
    c.matingPart = mate;
    c.terminals = std::move(terminals);
    c.panelMount = panel;
    return c;
}

// A cut-down Deutsch catalog (ratings and wire ranges as in the seed library).
Library deutsch()
{
    Library lib;
    lib.pinParts = {terminal(u"P20"_s, 22, 16, u"20"_s, 7.5), terminal(u"S20"_s, 22, 16, u"20"_s, 7.5),
                    terminal(u"P16"_s, 20, 16, u"16"_s, 13), terminal(u"S16"_s, 20, 16, u"16"_s, 13),
                    terminal(u"P16-14"_s, 14, 14, u"16"_s, 13), terminal(u"S16-14"_s, 14, 14, u"16"_s, 13),
                    terminal(u"P12"_s, 14, 12, u"12"_s, 25), terminal(u"S12"_s, 14, 12, u"12"_s, 25)};
    const QStringList pins16{u"P16"_s, u"P16-14"_s}, sockets16{u"S16"_s, u"S16-14"_s};
    lib.connectorParts = {
        housing(u"DTM04-2P"_s, u"Deutsch DTM"_s, Gender::Male, 2, u"20"_s, u"DTM06-2S"_s, {u"P20"_s}, false),
        housing(u"DTM06-2S"_s, u"Deutsch DTM"_s, Gender::Female, 2, u"20"_s, u"DTM04-2P"_s, {u"S20"_s}, false),
        housing(u"DTM04-12PA-L012"_s, u"Deutsch DTM"_s, Gender::Male, 12, u"20"_s, u"DTM06-12SA"_s, {u"P20"_s}, true),
        housing(u"DTM06-12SA"_s, u"Deutsch DTM"_s, Gender::Female, 12, u"20"_s, u"DTM04-12PA"_s, {u"S20"_s}, false),
        housing(u"DT04-6P-L012"_s, u"Deutsch DT"_s, Gender::Male, 6, u"16"_s, u"DT06-6S"_s, pins16, true),
        housing(u"DT06-6S"_s, u"Deutsch DT"_s, Gender::Female, 6, u"16"_s, u"DT04-6P"_s, sockets16, false),
        housing(u"DT04-4P-L012"_s, u"Deutsch DT"_s, Gender::Male, 4, u"16"_s, u"DT06-4S"_s, pins16, true),
        housing(u"DT06-4S"_s, u"Deutsch DT"_s, Gender::Female, 4, u"16"_s, u"DT04-4P"_s, sockets16, false),
        housing(u"DTP04-4P-L012"_s, u"Deutsch DTP"_s, Gender::Male, 4, u"12"_s, u"DTP06-4S"_s, {u"P12"_s}, true),
        housing(u"DTP06-4S"_s, u"Deutsch DTP"_s, Gender::Female, 4, u"12"_s, u"DTP04-4P"_s, {u"S12"_s}, false),
    };
    return lib;
}

Wire wire(const QString &id, WireEnd a, WireEnd b)
{
    Wire w;
    w.id = id;
    w.endA = std::move(a);
    w.endB = std::move(b);
    return w;
}

Connector connector(const QString &id, int pins)
{
    Connector c;
    c.id = id;
    c.label = id.toUpper();
    for (int i = 1; i <= pins; ++i)
        c.pins.push_back(Pin{id + QString::number(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
    return c;
}

// ECU and ENGINE connectors joined by one segment; wire i runs ECU i to ENGINE i.
Harness twoEnds(const std::vector<std::pair<double, std::optional<double>>> &wires)
{
    Harness h;
    h.connectors = {connector(u"ecu"_s, 12), connector(u"eng"_s, 12)};
    for (size_t i = 0; i < wires.size(); ++i) {
        Wire w;
        w.id = u"w"_s + QString::number(i + 1);
        w.name = w.id.toUpper();
        w.endA = PinRef{u"ecu"_s, u"ecu"_s + QString::number(i + 1)};
        w.endB = PinRef{u"eng"_s, u"eng"_s + QString::number(i + 1)};
        w.gauge = Gauge{wires[i].first, GaugeSystem::Awg};
        w.currentA = wires[i].second;
        h.wires.push_back(w);
    }
    h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"ecu"_s, QPointF(0, 0), {}, {}},
                     LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"eng"_s, QPointF(500, 0), {}, {}}};
    LayoutSegment s;
    s.id = u"seg"_s;
    s.nodeA = u"n1"_s;
    s.nodeB = u"n2"_s;
    s.lengthMm = 1000;
    h.layoutSegments = {s};
    return h;
}

std::vector<QString> ids(const Harness &h)
{
    std::vector<QString> out;
    for (const Wire &w : h.wires)
        out.push_back(w.id);
    return out;
}

} // namespace

class TestBulkhead : public QObject
{
    Q_OBJECT

private slots:
    void bulkheadSplitsModulesAndSheets()
    {
        // ECU - wires - BH1-J | mated | BH1-P - wires - splice - SENSOR, all on one sheet.
        Harness h;
        h.connectors = {connector(u"ecu"_s, 2), connector(u"j"_s, 2), connector(u"p"_s, 2), connector(u"sensor"_s, 2)};
        h.connectors[0].label = u"ECU"_s;
        h.connectors[1].label = u"BH1-J"_s;
        h.connectors[2].label = u"BH1-P"_s;
        h.connectors[3].label = u"SENSOR"_s;
        h.connectors[1].mateId = u"p"_s;
        h.connectors[2].mateId = u"j"_s;
        Splice sp;
        sp.id = u"sp"_s;
        sp.label = u"S1"_s;
        h.splices = {sp};
        auto pin = [&](const QString &c, int i) {
            for (const Connector &x : h.connectors)
                if (x.id == c)
                    return WireEnd{PinRef{c, x.pins[size_t(i)].id}};
            return WireEnd{};
        };
        h.wires = {wire(u"w1"_s, pin(u"ecu"_s, 0), pin(u"j"_s, 0)), wire(u"w2"_s, pin(u"ecu"_s, 1), pin(u"j"_s, 1)),
                   wire(u"w3"_s, pin(u"p"_s, 0), SpliceRef{u"sp"_s}), wire(u"w4"_s, pin(u"p"_s, 1), SpliceRef{u"sp"_s}),
                   wire(u"w5"_s, SpliceRef{u"sp"_s}, pin(u"sensor"_s, 0))};
        const double xs[] = {0, 400, 800, 1600};
        for (size_t i = 0; i < h.connectors.size(); ++i)
            h.schematic.placements[h.connectors[i].id].position = QPointF(xs[i], 100);
        h.schematic.placements[u"sp"_s].position = QPointF(1200, 100);
        QVERIFY(splitByBulkheads(h));
        QCOMPARE(wiredSections(h).size(), size_t(2));

        Harness s = h;
        const ModuleSync sync = syncModulesAndSheets(s);
        QVERIFY(sync.conflicts.isEmpty());
        QCOMPARE(s.modules.size(), size_t(2));
        QCOMPARE(s.modules[0].name, u"ECU side"_s);
        const QString cabin = s.connectors[0].moduleId, engine = s.connectors[3].moduleId;
        QVERIFY(!cabin.isEmpty() && !engine.isEmpty() && cabin != engine);
        QCOMPARE(s.connectors[1].moduleId, cabin);
        QCOMPARE(s.connectors[2].moduleId, engine);
        QCOMPARE(s.splices[0].moduleId, engine);
        // One sheet per module; the single own sheet emptied and went.
        QCOMPARE(s.schematic.sheets.size(), size_t(2));
        QString cabinSheet, engineSheet;
        for (const SchematicSheet &sheet : s.schematic.sheets)
            (sheet.moduleId == cabin ? cabinSheet : engineSheet) = sheet.id;
        QVERIFY(!cabinSheet.isEmpty() && !engineSheet.isEmpty());
        QCOMPARE(s.schematic.sheetOf(u"ecu"_s), cabinSheet);
        QCOMPARE(s.schematic.sheetOf(u"sensor"_s), engineSheet);
        QVERIFY(!s.schematic.isOnSheet(u"ecu"_s, engineSheet));
        // Both bulkhead halves on both sheets, at the right edge, own half inside.
        for (const QString &half : {u"j"_s, u"p"_s}) {
            QVERIFY(s.schematic.isOnSheet(half, cabinSheet));
            QVERIFY(s.schematic.isOnSheet(half, engineSheet));
        }
        QCOMPARE(s.schematic.sheetOf(u"j"_s), cabinSheet);
        QCOMPARE(s.schematic.sheetOf(u"p"_s), engineSheet);
        const auto at = [&](const QString &item, const QString &sheet) { return *s.schematic.positionOn(item, sheet); };
        QVERIFY(at(u"j"_s, cabinSheet).x() > at(u"ecu"_s, cabinSheet).x());
        QVERIFY(at(u"p"_s, cabinSheet).x() > at(u"j"_s, cabinSheet).x());
        QVERIFY(at(u"p"_s, engineSheet).x() > at(u"sensor"_s, engineSheet).x());
        QVERIFY(at(u"j"_s, engineSheet).x() > at(u"p"_s, engineSheet).x());
        // Wires are drawn on their module's sheet.
        for (const Wire &w : s.wires) {
            const WireSheets ws = wireSheets(s, w);
            const QString want = moduleOfWire(s, w) == cabin ? cabinSheet : engineSheet;
            QVERIFY2(ws.drawnOn(want), qPrintable(w.id));
        }
        // Again: nothing changes, and an arrangement made on a module sheet stays.
        s.schematic.placements[u"ecu"_s].position = QPointF(-300, 50);
        Harness again = s;
        const ModuleSync second = syncModulesAndSheets(again);
        QVERIFY(second.notes.isEmpty());
        QCOMPARE(again, s);

        // A piece with no connector (a ground strap between two ring terminals) is a module
        // named after its wire.
        Harness strap = h;
        for (const QString &id : {u"eye1"_s, u"eye2"_s}) {
            FreeEnd f;
            f.id = id;
            f.kind = FreeEndKind::RingTerminal;
            strap.freeEnds.push_back(f);
        }
        Wire w6 = wire(u"w6"_s, FreeEndRef{u"eye1"_s}, FreeEndRef{u"eye2"_s});
        w6.name = u"Engine to body ground strap"_s;
        strap.wires.push_back(w6);
        syncModulesAndSheets(strap);
        QCOMPARE(strap.modules.size(), size_t(3));
        QCOMPARE(strap.modules[2].name, u"Engine to body ground strap"_s);
    }

    void moduleSheetsKeepSheetsOfYourOwn()
    {
        // Two own sheets: items keep them, and show on their module sheets as well.
        Harness h;
        h.connectors = {connector(u"a"_s, 1), connector(u"j"_s, 1), connector(u"p"_s, 1), connector(u"b"_s, 1)};
        h.connectors[1].mateId = u"p"_s;
        h.connectors[2].mateId = u"j"_s;
        h.wires = {wire(u"w1"_s, PinRef{u"a"_s, h.connectors[0].pins[0].id}, PinRef{u"j"_s, h.connectors[1].pins[0].id}),
                   wire(u"w2"_s, PinRef{u"p"_s, h.connectors[2].pins[0].id}, PinRef{u"b"_s, h.connectors[3].pins[0].id})};
        h.schematic.sheets.push_back(SchematicSheet{u"sheet2"_s, u"Power"_s, {}});
        h.schematic.placements[u"b"_s].sheetId = u"sheet2"_s;
        h.schematic.placements[u"p"_s].sheetId = u"sheet2"_s;
        Harness s = h;
        syncModulesAndSheets(s);
        QCOMPARE(s.schematic.sheets.size(), size_t(4));
        QCOMPARE(s.schematic.sheetOf(u"a"_s), kDefaultSheetId);
        QCOMPARE(s.schematic.sheetOf(u"b"_s), u"sheet2"_s);
        QCOMPARE(s.schematic.sheetsOf(u"a"_s).size(), size_t(2));
        // A wire joining items of two modules is left to the user.
        Harness c = s;
        c.wires.push_back(wire(u"w3"_s, PinRef{u"a"_s, c.connectors[0].pins[0].id}, PinRef{u"b"_s, c.connectors[3].pins[0].id}));
        QVERIFY(!syncModulesAndSheets(c).conflicts.isEmpty());
        // No bulkhead: no modules, nothing changes.
        Harness plain = h;
        for (Connector &x : plain.connectors)
            x.mateId.clear();
        Harness untouched = plain;
        syncModulesAndSheets(plain);
        QCOMPARE(plain, untouched);
    }

    void wiresThroughASegmentAndTheirSides()
    {
        Harness h = twoEnds({{18, 5.0}, {20, std::nullopt}});
        std::swap(h.wires[1].endA, h.wires[1].endB); // w2 runs ENGINE to ECU
        const auto crossing = wiresThroughSegment(h, u"seg"_s);
        QCOMPARE(crossing.size(), size_t(2));
        QVERIFY(crossing[0].endAOnNodeASide);
        QVERIFY(!crossing[1].endAOnNodeASide);
        QVERIFY(wiresThroughSegment(h, u"missing"_s).empty());
    }

    void oneHousingTakesEveryWire()
    {
        // 14 AWG at 10 A is past DTM's 22-16 AWG: DT, the next family up, takes all three.
        // Three wires and a spare: the 4-way flange receptacle.
        const Harness h = twoEnds({{18, 5.0}, {20, std::nullopt}, {14, 10.0}});
        const BulkheadPlan plan = planBulkhead(h, deutsch(), ids(h), {});
        QVERIFY2(plan.usable(), qPrintable(plan.problems.join(u'\n')));
        QCOMPARE(plan.housings.size(), size_t(1));
        const BulkheadHousing &bh = plan.housings[0];
        QCOMPARE(bh.receptacle.partNumber, u"DT04-4P-L012"_s);
        QCOMPARE(bh.plug.partNumber, u"DT06-4S"_s);
        QCOMPARE(bh.cavities.size(), size_t(3));
        QCOMPARE(bh.cavities[0].pinTerminal, u"P16"_s);
        QCOMPARE(bh.cavities[2].wireId, u"w3"_s);
        QCOMPARE(bh.cavities[2].pinTerminal, u"P16-14"_s);
        QCOMPARE(bh.cavities[2].socketTerminal, u"S16-14"_s);
        QCOMPARE(bh.cavities[2].cavity, u"3"_s);
        QCOMPARE(plan.notes.size(), qsizetype(1)); // w2 sized by gauge alone
        QVERIFY(plan.notes[0].contains(u"W2"_s));

        // The fewest cavities win before the smaller contacts: a 20 AWG wire gets the DT
        // 4-way flange receptacle, not the 12-way DTM one (the only DTM flange receptacle).
        const Harness small = twoEnds({{20, 2.0}});
        QCOMPARE(planBulkhead(small, deutsch(), ids(small), {}).housings[0].receptacle.partNumber,
                 u"DT04-4P-L012"_s);
        // Inline housings when allowed: DTM 2-way (one wire and one spare) ties nothing smaller.
        BulkheadOptions inlineOk;
        inlineOk.panelMountReceptacle = false;
        QCOMPARE(planBulkhead(small, deutsch(), ids(small), inlineOk).housings[0].receptacle.partNumber,
                 u"DTM04-2P"_s);
        inlineOk.spares = 2;
        QCOMPARE(planBulkhead(small, deutsch(), ids(small), inlineOk).housings[0].receptacle.partNumber,
                 u"DT04-4P-L012"_s);
        // Same cavities: the lower-rated family. Without DT, the 12-way DTM.
        BulkheadOptions dtmOnly;
        dtmOnly.families = {u"Deutsch DTM"_s};
        QCOMPARE(planBulkhead(small, deutsch(), ids(small), dtmOnly).housings[0].receptacle.partNumber,
                 u"DTM04-12PA-L012"_s);
    }

    void wiresSplitAcrossFamiliesWhenNoneTakesAll()
    {
        // 22 AWG fits only DTM; 12 AWG at 20 A only DTP.
        const Harness h = twoEnds({{22, 0.1}, {12, 20.0}});
        const BulkheadPlan plan = planBulkhead(h, deutsch(), ids(h), {});
        QVERIFY2(plan.usable(), qPrintable(plan.problems.join(u'\n')));
        QCOMPARE(plan.housings.size(), size_t(2));
        QCOMPARE(plan.housings[0].receptacle.family, u"Deutsch DTM"_s);
        QCOMPARE(plan.housings[1].receptacle.partNumber, u"DTP04-4P-L012"_s);
        QVERIFY(plan.notes.join(u' ').contains(u"2 mated pairs"_s));

        // Family filter: without DTM, the 22 AWG wire fits nothing.
        BulkheadOptions noDtm;
        noDtm.families = {u"Deutsch DT"_s, u"Deutsch DTP"_s};
        const BulkheadPlan filtered = planBulkhead(h, deutsch(), ids(h), noDtm);
        QVERIFY(!filtered.usable());
        QCOMPARE(filtered.problems.size(), qsizetype(1));
        QVERIFY(filtered.problems[0].contains(u"22 AWG"_s));
    }

    void powerFeedThruTakesACableOnItsStud()
    {
        // A one-pole power feed-thru (RADLOK-like): the panel half ends on a threaded stud, the
        // plug is its own crimp contact (4 AWG to 25 mm2, 120 A). It takes the cable no Deutsch
        // contact does, keeps no spare, and the plan says a ring lug is still to choose.
        Library lib = deutsch();
        PinPart barrel = terminal(u"PLUG"_s, 4, 4, u"R5.7"_s, 120);
        barrel.wireMax = Gauge{25, GaugeSystem::Mm2};
        lib.pinParts.push_back(barrel);
        ConnectorPart feedThru = housing(u"FT"_s, u"RADLOK"_s, Gender::Male, 1, u"R5.7"_s, u"PLUG"_s, {}, true);
        feedThru.studThread = u"M6 x 1.0"_s;
        lib.connectorParts.push_back(feedThru);
        lib.connectorParts.push_back(housing(u"PLUG"_s, u"RADLOK"_s, Gender::Female, 1, u"R5.7"_s, u"FT"_s, {u"PLUG"_s}, false));
        const Harness h = twoEnds({{18, 1.0}, {4, 80.0}});
        const BulkheadPlan plan = planBulkhead(h, lib, ids(h), {});
        QVERIFY2(plan.usable(), qPrintable(plan.problems.join(u'\n')));
        QCOMPARE(plan.housings.size(), size_t(2));
        const BulkheadHousing &power = plan.housings[1];
        QCOMPARE(power.receptacle.partNumber, u"FT"_s);
        QCOMPARE(power.cavities.size(), size_t(1));
        QCOMPARE(power.cavities[0].wireId, u"w2"_s);
        QVERIFY(power.cavities[0].pinTerminal.isEmpty()); // the stud: a ring lug, chosen later
        QCOMPARE(power.cavities[0].socketTerminal, u"PLUG"_s);
        QVERIFY(plan.notes.join(u' ').contains(u"M6 x 1.0 stud of FT"_s));
        // Over the plug's 120 A, or under its smallest wire, the cable fits nothing.
        QVERIFY(!planBulkhead(twoEnds({{4, 150.0}}), lib, {u"w1"_s}, {}).usable());
        QVERIFY(!planBulkhead(twoEnds({{8, 30.0}}), lib, {u"w1"_s}, {}).usable());
        // Two stud halves would leave the wire on no contact at all.
        ConnectorPart studPlug = lib.connectorParts.back();
        studPlug.studThread = u"M6 x 1.0"_s;
        lib.connectorParts.back() = studPlug;
        QVERIFY(!planBulkhead(twoEnds({{4, 80.0}}), lib, {u"w1"_s}, {}).usable());
    }

    void currentOverEveryContactIsAProblem()
    {
        const Harness h = twoEnds({{10, 40.0}});
        const BulkheadPlan plan = planBulkhead(h, deutsch(), ids(h), {});
        QVERIFY(!plan.usable());
        QVERIFY(plan.problems[0].contains(u"40 A"_s));
        // A terminal with no rating does not carry a known current.
        Library lib = deutsch();
        for (PinPart &p : lib.pinParts)
            p.ratedCurrentA.reset();
        const Harness light = twoEnds({{18, 1.0}});
        QVERIFY(!planBulkhead(light, lib, ids(light), {}).usable());
        const Harness unknown = twoEnds({{18, std::nullopt}});
        QVERIFY(planBulkhead(unknown, lib, ids(unknown), {}).usable());
    }

    void cableConductorsTakeConsecutiveCavities()
    {
        // w1 and w3 are a twisted pair with w4 as its shield: cavities 1, 2, 3; w2 then 4.
        Harness h = twoEnds({{20, 1.0}, {20, 1.0}, {20, 1.0}, {20, std::nullopt}});
        Cable c;
        c.id = u"tp"_s;
        c.wireIds = {u"w1"_s, u"w3"_s};
        c.shieldWireId = u"w4"_s;
        h.cables = {c};
        const BulkheadPlan plan = planBulkhead(h, deutsch(), ids(h), {});
        QVERIFY(plan.usable());
        std::vector<QString> order;
        for (const BulkheadCavity &cv : plan.housings[0].cavities)
            order.push_back(cv.wireId);
        QCOMPARE(order, (std::vector<QString>{u"w1"_s, u"w3"_s, u"w4"_s, u"w2"_s}));
    }

    void tooManyWiresFillSeveralHousings()
    {
        // Seven 16 AWG wires in DT: the 6-way takes five (one spare), the 4-way the other two.
        std::vector<std::pair<double, std::optional<double>>> seven(7, {16, 12.0});
        const Harness h = twoEnds(seven);
        const BulkheadPlan plan = planBulkhead(h, deutsch(), ids(h), {});
        QVERIFY2(plan.usable(), qPrintable(plan.problems.join(u'\n')));
        QCOMPARE(plan.housings.size(), size_t(2));
        QCOMPARE(plan.housings[0].receptacle.partNumber, u"DT04-6P-L012"_s);
        QCOMPARE(plan.housings[0].cavities.size(), size_t(5));
        QCOMPARE(plan.housings[1].receptacle.partNumber, u"DT04-4P-L012"_s);
        QCOMPARE(plan.housings[1].cavities.size(), size_t(2));
    }
};

QTEST_GUILESS_MAIN(TestBulkhead)
#include "tst_bulkhead.moc"
