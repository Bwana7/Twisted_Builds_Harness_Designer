// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/Bulkhead.h"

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
