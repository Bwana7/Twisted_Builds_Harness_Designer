// SPDX-License-Identifier: GPL-3.0-or-later
#include "SampleHarness.h"
#include "calc/WireLength.h"
#include "model/Queries.h"

#include <QTest>

using namespace tbh;
using namespace tbh::calc;
using namespace Qt::StringLiterals;

using namespace tbh::testing;


class TestWireLength : public QObject
{
    Q_OBJECT

private slots:
    void rounding()
    {
        QCOMPARE(roundUpToIncrement(808.5, 5), 810.0);
        QCOMPARE(roundUpToIncrement(810.0, 5), 810.0);
        QCOMPARE(roundUpToIncrement(100.0000000001, 1), 100.0); // float noise is not a step
        QCOMPARE(roundUpToIncrement(100.01, 1), 101.0);
        QCOMPARE(roundUpToIncrement(12.34, 0), 12.34); // no rounding
    }

    void pinToPin()
    {
        const Harness h = sample();
        const LayoutGraph g(h);
        const WireLength l = wireLength(h, g, wireById(h, u"w1"_s));
        // base 300 + 450 = 750; ends 10 + 10 = 20; loop 770 * 5 % = 38.5;
        // total 808.5; cut rounds up to 810.
        QCOMPARE(l.status, RouteStatus::Ok);
        QCOMPARE(l.segmentIds, (std::vector<QString>{u"seg1"_s, u"seg2"_s}));
        QCOMPARE(l.baseMm, 750.0);
        QCOMPARE(l.endAllowanceAMm, 10.0);
        QCOMPARE(l.endAllowanceBMm, 10.0);
        QCOMPARE(l.serviceLoopMm, 38.5);
        QCOMPARE(l.totalMm, 808.5);
        QCOMPARE(l.cutMm, 810.0);
        QVERIFY(!l.overridden);
    }

    void pinToSplice()
    {
        const Harness h = sample();
        const WireLength l = wireLength(h, LayoutGraph(h), wireById(h, u"w2"_s));
        // base 300 + 120 = 420; ends 10 + 5 = 15; 435 * 1.05 = 456.75; cut 460.
        QCOMPARE(l.baseMm, 420.0);
        QCOMPARE(l.totalMm, 456.75);
        QCOMPARE(l.cutMm, 460.0);
    }

    void spliceToFlyingLead()
    {
        const Harness h = sample();
        const WireLength l = wireLength(h, LayoutGraph(h), wireById(h, u"w3"_s));
        // The lead segment counts: base 80; ends 5 + 0 = 5; 85 * 1.05 = 89.25; cut 90.
        QCOMPARE(l.baseMm, 80.0);
        QCOMPARE(l.totalMm, 89.25);
        QCOMPARE(l.cutMm, 90.0);
    }

    void freeEndKindPicksAllowance()
    {
        Harness h = sample();
        h.freeEnds[0].kind = FreeEndKind::RingTerminal;
        const WireLength l = wireLength(h, LayoutGraph(h), h.wires[2]);
        // base 80; ends 5 + 15 = 20; 100 * 1.05 = 105; cut 105.
        QCOMPARE(l.totalMm, 105.0);
        QCOMPARE(l.cutMm, 105.0);
    }

    void overrideWins()
    {
        const Harness h = sample();
        const WireLength l = wireLength(h, LayoutGraph(h), wireById(h, u"w4"_s));
        // Routed like w1 (808.5 before override) but the manual 1000 mm is the cut length.
        QVERIFY(l.overridden);
        QCOMPARE(l.totalMm, 808.5);
        QCOMPARE(l.cutMm, 1000.0);
        QVERIFY(l.isKnown());
    }

    void unplacedEnd()
    {
        const Harness h = sample();
        const WireLength l = wireLength(h, LayoutGraph(h), wireById(h, u"w5"_s));
        QCOMPARE(l.status, RouteStatus::EndBNotInLayout);
        QVERIFY(!l.isKnown());
    }

    void noPath()
    {
        Harness h = sample();
        h.layoutSegments.erase(h.layoutSegments.begin() + 1); // drop seg2
        QCOMPARE(LayoutGraph(h).route(wireById(h, u"w1"_s)).status, RouteStatus::NoPath);
    }

    void cycleUsesShortestPathAndOverride()
    {
        Harness h = sample();
        h.layoutSegments.push_back(segment(u"direct"_s, u"n1"_s, u"n3"_s, 500));
        const LayoutGraph g(h);
        // 500 direct beats 300 + 450.
        QCOMPARE(wireLength(h, g, h.wires[0]).baseMm, 500.0);

        Wire forced = h.wires[0];
        forced.routeSegmentIds = {u"seg1"_s, u"seg2"_s};
        QCOMPARE(wireLength(h, g, forced).baseMm, 750.0);

        forced.routeSegmentIds = {u"seg1"_s, u"seg3"_s}; // ends at the splice, not the sensor
        QCOMPARE(g.route(forced).status, RouteStatus::InvalidOverride);
    }

    void sameNodeBothEnds()
    {
        Harness h = sample();
        h.wires.push_back(wire(u"loop"_s, PinRef{u"ecu"_s, u"ecu1"_s}, PinRef{u"ecu"_s, u"ecu2"_s}));
        const WireLength l = wireLength(h, LayoutGraph(h), h.wires.back());
        // base 0; ends 10 + 10 = 20; 20 * 1.05 = 21; cut 25.
        QCOMPARE(l.status, RouteStatus::Ok);
        QCOMPARE(l.baseMm, 0.0);
        QCOMPARE(l.cutMm, 25.0);
    }

    void segmentUsage()
    {
        const Harness h = sample();
        const auto usage = wiresBySegment(h, LayoutGraph(h));
        // seg1 carries w1, w2, w4 (w3 starts at the splice; w5 is unrouted).
        QCOMPARE(usage.value(u"seg1"_s), (std::vector<QString>{u"w1"_s, u"w2"_s, u"w4"_s}));
        QCOMPARE(usage.value(u"seg2"_s), (std::vector<QString>{u"w1"_s, u"w4"_s}));
        QCOMPARE(usage.value(u"seg3"_s), (std::vector<QString>{u"w2"_s}));
        QCOMPARE(usage.value(u"seg4"_s), (std::vector<QString>{u"w3"_s}));
    }

    void pointAlongRoute()
    {
        const Harness h = sample();
        const LayoutGraph g(h);
        const Wire &w1 = wireById(h, u"w1"_s); // n1 --seg1 300-- n2 --seg2 450-- n3
        // 100 from end A: inside seg1, 100 from n1 (its node A).
        auto p = calc::pointAlongRoute(g, w1, false, 100);
        QVERIFY(p);
        QCOMPARE(p->segmentId, u"seg1"_s);
        QVERIFY(p->fromNodeA);
        QCOMPARE(p->offsetMm, 100.0);
        // 300 from end A is exactly the branch point n2.
        p = calc::pointAlongRoute(g, w1, false, 300);
        QVERIFY(p);
        QCOMPARE(p->atNodeId, u"n2"_s);
        QVERIFY(p->segmentId.isEmpty());
        // 500 from end A: 500 - 300 = 200 into seg2 from n2 (its node A).
        p = calc::pointAlongRoute(g, w1, false, 500);
        QVERIFY(p);
        QCOMPARE(p->segmentId, u"seg2"_s);
        QVERIFY(p->fromNodeA);
        QCOMPARE(p->offsetMm, 200.0);
        // 100 from end B (n3): inside seg2, 100 from n3, which is seg2's node B.
        p = calc::pointAlongRoute(g, w1, true, 100);
        QVERIFY(p);
        QCOMPARE(p->segmentId, u"seg2"_s);
        QVERIFY(!p->fromNodeA);
        QCOMPARE(p->offsetMm, 100.0);
        // Not strictly between the ends: 0, the full 750, beyond it; unrouted w5.
        QVERIFY(!calc::pointAlongRoute(g, w1, false, 0));
        QVERIFY(!calc::pointAlongRoute(g, w1, false, 750));
        QVERIFY(!calc::pointAlongRoute(g, w1, false, 800));
        QVERIFY(!calc::pointAlongRoute(g, wireById(h, u"w5"_s), false, 10));
    }

    void factoryParts()
    {
        Harness h = sample();
        h.wires[0].factory = true; // w1
        h.wires[3].factory = true; // w4
        h.connectors[2].factory = true; // lamp, placed below with no segments
        h.layoutNodes.push_back(node(u"n6"_s, LayoutNodeType::Connector, u"lamp"_s));
        const LayoutGraph g(h);
        const FactoryParts parts = factoryOnlyParts(h, wiresBySegment(h, g));
        // seg1 also carries w2 (not factory); seg2 carries only w1 and w4.
        QCOMPARE(parts.segmentIds, QSet<QString>{u"seg2"_s});
        // n3 has only seg2; n2 and n1 also have seg1; n6 is a factory connector on its own.
        QCOMPARE(parts.nodeIds, (QSet<QString>{u"n3"_s, u"n6"_s}));

        // An empty segment (no routed wires) counts only between two factory connectors:
        // n3 (sensor) - n6 (lamp) once the sensor is factory; n1 (ecu, not factory) - n6 never.
        // Both are long (5000 mm) so no wire takes them as a shortcut.
        h.layoutSegments.push_back(LayoutSegment{u"seg5"_s, u"n3"_s, u"n6"_s, 5000, {}, {}, SleevingCoverage::Full,
                                                 std::nullopt, {}});
        h.layoutSegments.push_back(LayoutSegment{u"seg6"_s, u"n1"_s, u"n6"_s, 5000, {}, {}, SleevingCoverage::Full,
                                                 std::nullopt, {}});
        h.connectors[1].factory = true; // sensor
        const LayoutGraph g2(h);
        const FactoryParts empty = factoryOnlyParts(h, wiresBySegment(h, g2));
        QCOMPARE(empty.segmentIds, (QSet<QString>{u"seg2"_s, u"seg5"_s}));
        // n6 now also has seg6 (not factory), so it is no longer faded; n3 has seg2 and seg5.
        QCOMPARE(empty.nodeIds, QSet<QString>{u"n3"_s});
    }

    void nearestFactoryConnector()
    {
        Harness h = sample();
        QVERIFY(!calc::nearestFactoryConnector(h, LayoutGraph(h), u"n4"_s)); // none is factory
        h.connectors[0].factory = true; // ecu (n1)
        h.connectors[1].factory = true; // sensor (n3)
        // From the splice n4: ecu 120 + 300 = 420, sensor 120 + 450 = 570.
        auto nearest = calc::nearestFactoryConnector(h, LayoutGraph(h), u"n4"_s);
        QVERIFY(nearest);
        QCOMPARE(nearest->connectorId, u"ecu"_s);
        QCOMPARE(nearest->distanceMm, 420.0);
        h.connectors[0].factory = false;
        nearest = calc::nearestFactoryConnector(h, LayoutGraph(h), u"n4"_s);
        QVERIFY(nearest);
        QCOMPARE(nearest->connectorId, u"sensor"_s);
        QCOMPARE(nearest->distanceMm, 570.0);
    }

    void spliceRunLength()
    {
        Harness h = sample();
        // n4 sits between branch n2 and flying lead n5: seg3 120 + seg4 80 = 200.
        QCOMPARE(spliceRunLengthMm(h, u"n4"_s), std::optional<double>(200.0));
        // Not a pass-through splice: a branch node, and an unknown node.
        QCOMPARE(spliceRunLengthMm(h, u"n2"_s), std::nullopt);
        QCOMPARE(spliceRunLengthMm(h, u"nope"_s), std::nullopt);

        // A second splice n6 in the run (n4 --50-- n6 --30-- n5) extends it:
        // 120 + 50 + 30 = 200 from either splice.
        h.splices.push_back(Splice{u"sp2"_s, u"S2"_s, {}, {}});
        h.layoutNodes.push_back(node(u"n6"_s, LayoutNodeType::Splice, u"sp2"_s));
        h.layoutSegments[3] = segment(u"seg4"_s, u"n4"_s, u"n6"_s, 50);
        h.layoutSegments.push_back(segment(u"seg5"_s, u"n6"_s, u"n5"_s, 30));
        QCOMPARE(spliceRunLengthMm(h, u"n4"_s), std::optional<double>(200.0));
        QCOMPARE(spliceRunLengthMm(h, u"n6"_s), std::optional<double>(200.0));

        // A segment without a length leaves the total unknown.
        h.layoutSegments[4].lengthMm = 0;
        QCOMPARE(spliceRunLengthMm(h, u"n4"_s), std::nullopt);

        // A splice at the end of a stub (one segment) is not in a run.
        h.layoutSegments.pop_back();
        QCOMPARE(spliceRunLengthMm(h, u"n6"_s), std::nullopt);
    }

    void problems()
    {
        Harness h = sample();
        h.layoutSegments[3].lengthMm = 0;
        const auto problems = findProblems(h, h.library);
        QCOMPARE(problems.size(), size_t(2));
        QCOMPARE(problems[0].kind, Problem::Kind::UnroutedWire);
        QCOMPARE(problems[0].itemId, u"w5"_s);
        QVERIFY(problems[0].message.contains(u"LAMP"_s));
        QCOMPARE(problems[1].kind, Problem::Kind::SegmentWithoutLength);
        QCOMPARE(problems[1].itemId, u"seg4"_s);
    }

    // A built twisted cable's conductors get the twist take-up (default 5 % of the run);
    // bought or untwisted cables do not.
    void twistTakeUp()
    {
        Harness h = sample();
        h.cables = {cable(u"tp"_s, u"TP"_s, {u"w1"_s, u"w4"_s})}; // twisted, built
        const LayoutGraph g(h);
        WireLength l = wireLength(h, g, wireById(h, u"w1"_s));
        // base 750; ends 20; twist 750 * 5 % = 37.5; loop (750 + 20 + 37.5) * 5 % = 40.375;
        // total 847.875; cut rounds up to 850.
        QCOMPARE(l.twistTakeUpMm, 37.5);
        QCOMPARE(l.serviceLoopMm, 40.375);
        QCOMPARE(l.totalMm, 847.875);
        QCOMPARE(l.cutMm, 850.0);
        QVERIFY(isTwistedByBuilder(h, u"w4"_s));
        QVERIFY(!isTwistedByBuilder(h, u"w2"_s));

        // Take-up 10 %: twist 75; loop (750 + 20 + 75) * 5 % = 42.25; total 887.25; cut 890.
        h.settings.twistTakeUpPercent = 10;
        QCOMPARE(wireLength(h, g, wireById(h, u"w1"_s)).cutMm, 890.0);

        // Bought (twisted at the factory) or not twisted: no take-up, 810 as in pinToPin.
        h.cables[0].source = CableSource::Bought;
        QCOMPARE(wireLength(h, g, wireById(h, u"w1"_s)).cutMm, 810.0);
        h.cables[0].source = CableSource::Built;
        h.cables[0].twisted = false;
        QCOMPARE(wireLength(h, g, wireById(h, u"w1"_s)).cutMm, 810.0);
        // A shield is no conductor: no take-up.
        h.cables[0].twisted = true;
        h.cables[0].shieldWireId = u"w2"_s;
        QCOMPARE(wireLength(h, g, wireById(h, u"w2"_s)).twistTakeUpMm, 0.0);
    }

    // The run a cable's conductors share: segments every conductor is routed through.
    void cableRunLength()
    {
        Harness h = sample();
        const LayoutGraph g(h);
        // w1 and w4 both run seg1 + seg2: 300 + 450 = 750.
        QCOMPARE(cableRunLengthMm(g, h, cable(u"a"_s, {}, {u"w1"_s, u"w4"_s})), std::optional(750.0));
        // w1 (seg1, seg2) and w2 (seg1, seg3) share seg1: 300.
        QCOMPARE(cableRunLengthMm(g, h, cable(u"b"_s, {}, {u"w1"_s, u"w2"_s})), std::optional(300.0));
        // w5 is not routed: unknown.
        QVERIFY(!cableRunLengthMm(g, h, cable(u"c"_s, {}, {u"w1"_s, u"w5"_s})));
    }

    void cableProblems()
    {
        Harness h = sample();
        // w1 (seg1, seg2) and w2 (seg1, seg3) share seg1 and part at the branch, each on a
        // segment of its own: a normal breakout, not a split. w1 then runs 450 mm untwisted.
        Cable breakout = cable(u"breakout"_s, u"TP1"_s, {u"w1"_s, u"w2"_s});
        Cable pair = cable(u"pair"_s, u"TP2"_s, {u"w1"_s, u"w4"_s}); // same route, same ends: fine
        Cable bought = cable(u"bought"_s, u"CAN"_s, {u"w1"_s, u"w2"_s});
        bought.twisted = false; // neither twisted nor shielded: its run is not checked
        bought.source = CableSource::Bought;
        Cable withOd = bought;
        withOd.id = u"od"_s;
        withOd.jacketOdMm = 4.5;
        h.cables = {breakout, pair, bought, withOd};
        auto cableProblemsOf = [](const Harness &harness) {
            std::vector<Problem> found;
            for (const Problem &p : findProblems(harness, harness.library)) {
                if (p.kind == Problem::Kind::CableSplit || p.kind == Problem::Kind::CableWithoutDiameter
                    || p.kind == Problem::Kind::CableFanOut)
                    found.push_back(p);
            }
            return found;
        };
        std::vector<Problem> found = cableProblemsOf(h);
        QCOMPARE(found.size(), size_t(2));
        QCOMPARE(found[0].kind, Problem::Kind::CableFanOut);
        QCOMPARE(found[0].itemId, u"breakout"_s);
        QCOMPARE(found[0].severity, Problem::Severity::Warning); // no limit set
        QVERIFY(found[0].message.contains(u"450 mm"_s));
        QCOMPARE(found[1].kind, Problem::Kind::CableWithoutDiameter);
        QCOMPARE(found[1].itemId, u"bought"_s);

        // With a limit: over it is an error, within it nothing.
        h.settings.maxUntwistedMm = 400;
        found = cableProblemsOf(h);
        QCOMPARE(found[0].kind, Problem::Kind::CableFanOut);
        QCOMPARE(found[0].severity, Problem::Severity::Error);
        QVERIFY(found[0].message.contains(u"over the 400 mm limit"_s));
        h.settings.maxUntwistedMm = 500;
        QCOMPARE(cableProblemsOf(h).size(), size_t(1)); // only the jacket diameter

        // A breakout segment without a length: the fan-out waits on it.
        h.settings.maxUntwistedMm.reset();
        h.layoutSegments[2].lengthMm = 0; // seg3
        found = cableProblemsOf(h);
        QCOMPARE(found[0].kind, Problem::Kind::CableFanOut);
        QCOMPARE(found[0].severity, Problem::Severity::Incomplete);
    }

    // Past the branch w6 crosses seg3 and seg4 to its lead: outside the cable it shares with w1.
    void cableBreaksOutEarly()
    {
        Harness h = sample();
        h.connectors[0] = connector(u"ecu"_s, 6);
        h.wires.push_back(wire(u"w6"_s, PinRef{u"ecu"_s, u"ecu5"_s}, FreeEndRef{u"fl"_s}));
        h.cables = {cable(u"tp"_s, u"TP"_s, {u"w1"_s, u"w6"_s})};
        std::vector<Problem> found;
        for (const Problem &p : findProblems(h, h.library)) {
            if (p.kind == Problem::Kind::CableSplit || p.kind == Problem::Kind::CableFanOut)
                found.push_back(p);
        }
        QCOMPARE(found.size(), size_t(1));
        QCOMPARE(found[0].kind, Problem::Kind::CableSplit);
        QCOMPARE(found[0].severity, Problem::Severity::Error);
        QVERIFY(found[0].message.contains(u"break out early"_s));
        QVERIFY(found[0].message.contains(u"ECU : 5"_s));
        QVERIFY(!found[0].message.contains(u"ECU : 1"_s));
    }

    /* a(na) -s1- m1 -s2- m2 -s3- b(nb), and a detour m1 -d1- x -d2- m2. w1 and w2 take s1 s2 s3;
       w3's manual route takes s1 d1 d2 s3: it leaves the cable at m1 and rejoins it at m2. */
    void cableSplitsMidRun()
    {
        Harness h;
        h.connectors = {connector(u"a"_s, 3), connector(u"b"_s, 3)};
        h.wires = {wire(u"w1"_s, PinRef{u"a"_s, u"a1"_s}, PinRef{u"b"_s, u"b1"_s}),
                   wire(u"w2"_s, PinRef{u"a"_s, u"a2"_s}, PinRef{u"b"_s, u"b2"_s}),
                   wire(u"w3"_s, PinRef{u"a"_s, u"a3"_s}, PinRef{u"b"_s, u"b3"_s})};
        h.wires[2].routeSegmentIds = {u"s1"_s, u"d1"_s, u"d2"_s, u"s3"_s};
        h.layoutNodes = {node(u"na"_s, LayoutNodeType::Connector, u"a"_s), node(u"m1"_s, LayoutNodeType::Branch, {}),
                         node(u"m2"_s, LayoutNodeType::Branch, {}), node(u"nb"_s, LayoutNodeType::Connector, u"b"_s),
                         node(u"x"_s, LayoutNodeType::Branch, {})};
        h.layoutSegments = {segment(u"s1"_s, u"na"_s, u"m1"_s, 100), segment(u"s2"_s, u"m1"_s, u"m2"_s, 100),
                            segment(u"s3"_s, u"m2"_s, u"nb"_s, 100), segment(u"d1"_s, u"m1"_s, u"x"_s, 100),
                            segment(u"d2"_s, u"x"_s, u"m2"_s, 100)};
        h.cables = {cable(u"tp"_s, u"TP"_s, {u"w1"_s, u"w2"_s, u"w3"_s})};
        std::vector<Problem> found;
        for (const Problem &p : findProblems(h, h.library)) {
            if (p.kind == Problem::Kind::CableSplit || p.kind == Problem::Kind::CableFanOut)
                found.push_back(p);
        }
        QCOMPARE(found.size(), size_t(1));
        QCOMPARE(found[0].kind, Problem::Kind::CableSplit);
        QCOMPARE(found[0].severity, Problem::Severity::Error);
        QVERIFY(found[0].message.contains(u"splits mid-run"_s));
        QVERIFY(found[0].message.contains(u"A : 3"_s));  // the detoured wire
        QVERIFY(!found[0].message.contains(u"A : 1"_s)); // not the two that stay together
    }

    // The loop of cableSplitsMidRun: s2 (100 mm) or d1 + d2 (200 mm) between m1 and m2.
    static Harness loopHarness()
    {
        Harness h;
        h.connectors = {connector(u"a"_s, 3), connector(u"b"_s, 3)};
        h.wires = {wire(u"w1"_s, PinRef{u"a"_s, u"a1"_s}, PinRef{u"b"_s, u"b1"_s}),
                   wire(u"w2"_s, PinRef{u"a"_s, u"a2"_s}, PinRef{u"b"_s, u"b2"_s}),
                   wire(u"w3"_s, PinRef{u"a"_s, u"a3"_s}, PinRef{u"b"_s, u"b3"_s})};
        h.layoutNodes = {node(u"na"_s, LayoutNodeType::Connector, u"a"_s), node(u"m1"_s, LayoutNodeType::Branch, {}),
                         node(u"m2"_s, LayoutNodeType::Branch, {}), node(u"nb"_s, LayoutNodeType::Connector, u"b"_s),
                         node(u"x"_s, LayoutNodeType::Branch, {})};
        h.layoutSegments = {segment(u"s1"_s, u"na"_s, u"m1"_s, 100), segment(u"s2"_s, u"m1"_s, u"m2"_s, 100),
                            segment(u"s3"_s, u"m2"_s, u"nb"_s, 100), segment(u"d1"_s, u"m1"_s, u"x"_s, 100),
                            segment(u"d2"_s, u"x"_s, u"m2"_s, 100)};
        h.cables = {cable(u"tp"_s, u"TP"_s, {u"w1"_s, u"w2"_s, u"w3"_s})};
        return h;
    }

    // The lead (w1) is routed round the detour by hand; w2 and w3 follow it rather than taking
    // their own shortest path, so the cable stays whole.
    void cableFollowsItsLead()
    {
        Harness h = loopHarness();
        h.wires[0].routeSegmentIds = {u"s1"_s, u"d1"_s, u"d2"_s, u"s3"_s};
        const LayoutGraph g(h);
        const std::vector<QString> detour{u"s1"_s, u"d1"_s, u"d2"_s, u"s3"_s};
        QCOMPARE(g.route(wireById(h, u"w2"_s)).segmentIds, detour);
        QCOMPARE(g.route(wireById(h, u"w3"_s)).segmentIds, detour);
        for (const Problem &p : findProblems(h, h.library))
            QVERIFY(p.kind != Problem::Kind::CableSplit);
        // Not in a cable, w2 would take the short way.
        h.cables.clear();
        QCOMPARE(LayoutGraph(h).route(wireById(h, u"w2"_s)).segmentIds,
                 (std::vector<QString>{u"s1"_s, u"s2"_s, u"s3"_s}));
        // With every length still unknown (0), a follower keeps to the lead's run, not a tie.
        h = loopHarness();
        h.wires[0].routeSegmentIds = detour;
        for (LayoutSegment &s : h.layoutSegments)
            s.lengthMm = 0;
        QCOMPARE(LayoutGraph(h).route(wireById(h, u"w2"_s)).segmentIds, detour);
    }

    void cableRouteFixClearsStrayManualRoutes()
    {
        Harness h = loopHarness();
        h.wires[2].routeSegmentIds = {u"s1"_s, u"d1"_s, u"d2"_s, u"s3"_s}; // w3 strays by hand
        QCOMPARE(cableRouteFix(h, u"tp"_s), (std::vector<QString>{u"w3"_s}));
        h.wires[2].routeSegmentIds.clear();
        QVERIFY(cableRouteFix(h, u"tp"_s).empty()); // nothing left to fix
        for (const Problem &p : findProblems(h, h.library))
            QVERIFY(p.kind != Problem::Kind::CableSplit);
        // An early breakout is a layout matter: no routing fix.
        Harness early = sample();
        early.connectors[0] = connector(u"ecu"_s, 6);
        early.wires.push_back(wire(u"w6"_s, PinRef{u"ecu"_s, u"ecu5"_s}, FreeEndRef{u"fl"_s}));
        early.cables = {cable(u"tp"_s, u"TP"_s, {u"w1"_s, u"w6"_s})};
        QVERIFY(cableRouteFix(early, u"tp"_s).empty());
    }

    void problemSeverities()
    {
        Harness h = sample();
        h.layoutSegments[3].lengthMm = 0;
        for (const Problem &p : findProblems(h, h.library)) {
            if (p.kind == Problem::Kind::UnroutedWire)
                QCOMPARE(p.severity, Problem::Severity::Error);
            if (p.kind == Problem::Kind::SegmentWithoutLength)
                QCOMPARE(p.severity, Problem::Severity::Incomplete);
        }
    }

    void modulesAndMates()
    {
        // sample(): w1 and w4 run ECU to SENSOR, w5 ECU to LAMP, w2/w3 ECU to splice to lead.
        Harness h = sample();
        h.modules = {Module{u"eng"_s, u"Engine"_s, {}, {}, {}}, Module{u"body"_s, u"Body"_s, {}, {}, {}}};
        h.connectors[0].moduleId = u"eng"_s; // ECU
        h.connectors[1].moduleId = u"body"_s; // SENSOR: w1 and w4 now cross
        h.connectors[2].moduleId = u"gone"_s; // LAMP names a missing module
        auto of = [&](Problem::Kind kind) {
            std::vector<Problem> found;
            for (const Problem &p : findProblems(h, h.library)) {
                if (p.kind == kind)
                    found.push_back(p);
            }
            return found;
        };
        const auto crossing = of(Problem::Kind::ModuleCrossing);
        QCOMPARE(crossing.size(), size_t(2));
        QCOMPARE(crossing[0].itemId, u"w1"_s);
        QCOMPARE(crossing[0].severity, Problem::Severity::Error);
        QVERIFY2(crossing[0].message.contains(u"Engine"_s) && crossing[0].message.contains(u"Body"_s),
                 qPrintable(crossing[0].message));
        const auto unknown = of(Problem::Kind::UnknownModule);
        QCOMPARE(unknown.size(), size_t(1));
        QCOMPARE(unknown[0].itemId, u"lamp"_s);
        // w5 runs from ECU (Engine) to LAMP (missing module): not a crossing, the missing
        // module is reported instead. Splice and lead have no module: w2/w3 stay in Engine.
        QCOMPARE(moduleOfWire(h, h.wires[1]), u"eng"_s);
        QCOMPARE(moduleOfWire(h, h.wires[2]), QString());

        // Mates: one-sided, then mutual with a wired pin that has no partner.
        h.connectors[2].moduleId.clear();
        h.connectors[1].mateId = u"lamp"_s;
        auto mates = of(Problem::Kind::MateMismatch);
        QCOMPARE(mates.size(), size_t(1));
        QCOMPARE(mates[0].severity, Problem::Severity::Error);
        QVERIFY(mates[0].message.contains(u"does not mate"_s));
        h.connectors[2].mateId = u"sensor"_s; // LAMP has pin 1 only; SENSOR pin 2 carries w4
        h.connectors[1].gender = Gender::Male;
        h.connectors[2].gender = Gender::Male;
        mates = of(Problem::Kind::MateMismatch);
        QCOMPARE(mates.size(), size_t(3)); // same gender, cavity count, SENSOR 2 unmatched
        int errors = 0;
        for (const Problem &p : mates)
            errors += p.severity == Problem::Severity::Error;
        QCOMPARE(errors, 1);
        h.connectors[2].gender = Gender::Female;
        h.wires.erase(h.wires.begin() + 3); // w4 gone: SENSOR 2 is a spare
        QCOMPARE(of(Problem::Kind::MateMismatch).size(), size_t(1)); // the cavity count only
        h.connectors[1].mateId = u"sensor"_s; // mated to itself
        QCOMPARE(of(Problem::Kind::MateMismatch).size(), size_t(2)); // itself, LAMP one-sided
    }

    void duplicateCircuitIds()
    {
        Harness h = sample();
        h.wires[0].circuitId = u"C001"_s;
        h.wires[1].circuitId = u"c001"_s; // same id, other case
        h.wires[2].circuitId = u"C001"_s; // third use: still one problem for the id
        h.wires[3].circuitId = u"C002"_s;
        std::vector<Problem> found;
        for (const Problem &p : findProblems(h, h.library)) {
            if (p.kind == Problem::Kind::DuplicateCircuitId)
                found.push_back(p);
        }
        QCOMPARE(found.size(), size_t(1));
        QCOMPARE(found[0].itemId, h.wires[1].id); // reported on its second wire
        QVERIFY(found[0].message.contains(u"c001"_s));
    }
};

QTEST_GUILESS_MAIN(TestWireLength)
#include "tst_wirelength.moc"
