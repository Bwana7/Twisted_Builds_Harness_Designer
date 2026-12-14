// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/WireLength.h"
#include "model/Fragment.h"
#include "model/LayoutAttach.h"
#include "model/HarnessModel.h"
#include "model/Queries.h"
#include "SampleHarness.h"

#include <QLineF>
#include <QSignalSpy>
#include <QTest>

using namespace tbh;
using namespace Qt::StringLiterals;

namespace {

Connector connector(const QString &id, const QString &label, int pins)
{
    Connector c;
    c.id = id;
    c.label = label;
    for (int i = 1; i <= pins; ++i)
        c.pins.push_back(Pin{id + u"-p"_s + QString::number(i), QString::number(i), {}, {}, {}, false, {}, {}});
    return c;
}

Wire wire(const QString &id, WireEnd a, WireEnd b)
{
    Wire w;
    w.id = id;
    w.endA = std::move(a);
    w.endB = std::move(b);
    return w;
}

// J1 (2 pins) and J2 (1 pin), splice S1, flying lead F1; w1 J1.1-J2.1, w2 J1.2-S1, w3 S1-F1.
Harness sample()
{
    Harness h;
    h.connectors = {connector(u"j1"_s, u"J1"_s, 2), connector(u"j2"_s, u"J2"_s, 1)};
    h.splices = {Splice{u"s1"_s, u"S1"_s, {}, {}}};
    h.freeEnds = {FreeEnd{u"f1"_s, FreeEndKind::FlyingLead, u"L"_s, {}, {}}};
    h.wires = {wire(u"w1"_s, PinRef{u"j1"_s, u"j1-p1"_s}, PinRef{u"j2"_s, u"j2-p1"_s}),
               wire(u"w2"_s, PinRef{u"j1"_s, u"j1-p2"_s}, SpliceRef{u"s1"_s}),
               wire(u"w3"_s, SpliceRef{u"s1"_s}, FreeEndRef{u"f1"_s})};
    h.wires[0].name = u"5V"_s;
    h.schematic.placements[u"j1"_s] = SchematicPlacement{QPointF(1, 2), false, 0, {}};
    h.schematic.placements[u"s1"_s] = SchematicPlacement{QPointF(3, 4), false, 0, {}};
    h.schematic.placements[u"f1"_s] = SchematicPlacement{QPointF(5, 6), false, 0, {}};
    return h;
}


// A twisted, built cable of `wires` (no shield).
Cable cable(const QString &id, const QString &label, std::vector<QString> wires)
{
    Cable c;
    c.id = id;
    c.label = label;
    c.wireIds = std::move(wires);
    return c;
}

} // namespace

class TestModelOps : public QObject
{
    Q_OBJECT

private slots:
    void wiredItemsJoinTheNearestBranch()
    {
        // A and B in the layout, joined through branch point X. C gets two wires to A and one
        // to B: it joins the loom at X; D, wired only to C, joins after it.
        Harness h;
        h.connectors = {testing::connector(u"a"_s, 3), testing::connector(u"b"_s, 1), testing::connector(u"c"_s, 4),
                        testing::connector(u"d"_s, 1)};
        h.wires = {testing::wire(u"w1"_s, PinRef{u"c"_s, u"c1"_s}, PinRef{u"a"_s, u"a1"_s}),
                   testing::wire(u"w2"_s, PinRef{u"c"_s, u"c2"_s}, PinRef{u"a"_s, u"a2"_s}),
                   testing::wire(u"w3"_s, PinRef{u"c"_s, u"c3"_s}, PinRef{u"b"_s, u"b1"_s}),
                   testing::wire(u"w4"_s, PinRef{u"d"_s, u"d1"_s}, PinRef{u"c"_s, u"c4"_s})};
        h.layoutNodes = {testing::node(u"nA"_s, LayoutNodeType::Connector, u"a"_s),
                         testing::node(u"nX"_s, LayoutNodeType::Branch, {}),
                         testing::node(u"nB"_s, LayoutNodeType::Connector, u"b"_s)};
        h.layoutNodes[0].position = QPointF(0, 0);
        h.layoutNodes[1].position = QPointF(300, 0);
        h.layoutNodes[2].position = QPointF(600, 0);
        h.layoutSegments = {testing::segment(u"s1"_s, u"nA"_s, u"nX"_s, 500), testing::segment(u"s2"_s, u"nX"_s, u"nB"_s, 400)};
        QCOMPARE(calc::LayoutGraph(h).route(h.wires[0]).status == calc::RouteStatus::Ok, false);

        Harness after = h;
        const LayoutAttach attach = attachToLoom(after);
        QCOMPARE(attach.nodeIds.size(), size_t(2));
        const LayoutNode &c = after.layoutNodes[3];
        QCOMPARE(c.refId, u"c"_s);
        QVERIFY(c.autoPlaced);
        QCOMPARE(after.layoutSegments[2].nodeA, u"nX"_s);
        QCOMPARE(after.layoutSegments[2].nodeB, c.id);
        QCOMPARE(after.layoutSegments[2].lengthMm, 0.0);
        QCOMPARE(after.layoutNodes[4].refId, u"d"_s);
        QCOMPARE(after.layoutSegments[3].nodeA, u"nX"_s); // D through C's branch, not past connector C
        for (const LayoutNode &n : after.layoutNodes) {
            if (n.id != c.id)
                QVERIFY(QLineF(n.position, c.position).length() >= 40);
        }
        const calc::LayoutGraph graph(after);
        for (const Wire &w : after.wires)
            QVERIFY2(graph.route(w).status == calc::RouteStatus::Ok, qPrintable(w.id));
        QVERIFY(attach.notes.first().contains(u"C joins the loom at the branch nearest A"_s));
        // Done: again adds nothing.
        Harness again = after;
        QVERIFY(attachToLoom(again).nodeIds.empty());

        // Modules: C in B's module joins B's side of the loom, not A's.
        Harness m = h;
        m.modules = {Module{u"m1"_s, u"Front"_s, {}, {}, {}}, Module{u"m2"_s, u"Engine"_s, {}, {}, {}}};
        m.connectors[0].moduleId = u"m1"_s;
        m.connectors[1].moduleId = u"m2"_s;
        m.connectors[2].moduleId = u"m2"_s;
        m.layoutNodes.erase(m.layoutNodes.begin() + 1); // no branch: joins B's own point
        m.layoutSegments = {testing::segment(u"s1"_s, u"nA"_s, u"nB"_s, 900)};
        attachToLoom(m, {u"c"_s});
        QCOMPARE(m.layoutSegments.back().nodeA, u"nB"_s);
        // Only the items asked for.
        QVERIFY(std::none_of(m.layoutNodes.begin(), m.layoutNodes.end(), [](const LayoutNode &n) { return n.refId == u"d"_s; }));
    }

    void unitConversions()
    {
        // 1 in = 25.4 mm exactly; 1 cm = 10 mm.
        QCOMPARE(mmToUnits(25.4, Units::Inches), 1.0);
        QCOMPARE(mmToUnits(254.0, Units::Centimeters), 25.4);
        QCOMPARE(mmToUnits(12.5, Units::Millimeters), 12.5);
        QCOMPARE(unitsToMm(2.0, Units::Inches), 50.8);
        QCOMPARE(unitsToMm(3.5, Units::Centimeters), 35.0);
        QCOMPARE(unitsToMm(7.0, Units::Millimeters), 7.0);
    }

    void circuitIds()
    {
        Harness h = sample();
        QCOMPARE(nextCircuitId(h), u"C001"_s); // no ids yet
        h.wires[0].circuitId = u"C007"_s;
        h.wires[1].circuitId = u"C12"_s;   // still a number: 12
        h.wires[2].circuitId = u"PWR-1"_s; // another form: ignored
        QCOMPARE(nextCircuitId(h), u"C013"_s); // highest 12, + 1
        h.wires[1].circuitId = u"C1234"_s;
        QCOMPARE(nextCircuitId(h), u"C1235"_s); // more than three digits stay as they are
    }

    void findWireEndByName()
    {
        const Harness h = sample();
        QCOMPARE(findWireEnd(h, u"J1 : 2"_s), std::optional<WireEnd>(PinRef{u"j1"_s, u"j1-p2"_s}));
        QCOMPARE(findWireEnd(h, u" j1:2 "_s), std::optional<WireEnd>(PinRef{u"j1"_s, u"j1-p2"_s}));
        QCOMPARE(findWireEnd(h, u"s1"_s), std::optional<WireEnd>(SpliceRef{u"s1"_s}));
        QCOMPARE(findWireEnd(h, u"Flying lead L"_s), std::optional<WireEnd>(FreeEndRef{u"f1"_s}));
        QVERIFY(!findWireEnd(h, u"J1 : 9"_s));
        QVERIFY(!findWireEnd(h, u""_s));
    }

    void planPinConnectionsFromText()
    {
        const Harness h = sample();
        const PinRef j1p1{u"j1"_s, u"j1-p1"_s}; // w1 runs J1.1 - J2.1
        QCOMPARE(pinConnectionsText(h, j1p1), u"J2 : 1"_s);

        // Same end named again: nothing to do.
        QVERIFY(planPinConnections(h, j1p1, u"J2:1"_s).isEmpty());

        // Another end: w1 moves there (its far end is B) and keeps its name.
        PinConnectionPlan plan = planPinConnections(h, j1p1, u"S1"_s);
        QCOMPARE(plan.moves.size(), size_t(1));
        QCOMPARE(plan.moves[0].wireId, u"w1"_s);
        QVERIFY(plan.moves[0].endB);
        QCOMPARE(plan.moves[0].end, WireEnd(SpliceRef{u"s1"_s}));
        QVERIFY(plan.adds.empty() && plan.removals.empty());

        // Keep J2.1 and add two more (repeated name counted once): two new wires.
        plan = planPinConnections(h, j1p1, u"J2 : 1, S1, Flying lead L, s1"_s);
        QVERIFY(plan.moves.empty());
        QCOMPARE(plan.adds, (std::vector<WireEnd>{SpliceRef{u"s1"_s}, FreeEndRef{u"f1"_s}}));

        // Empty text: w1 goes.
        plan = planPinConnections(h, j1p1, u""_s);
        QCOMPARE(plan.removals, std::vector<QString>{u"w1"_s});

        // Two wires on a pin, one name left: the first moves, the second is removed.
        Harness two = h;
        two.wires.push_back(two.wires[0]);
        two.wires.back().id = u"w4"_s;
        two.wires.back().endB = SpliceRef{u"s1"_s};
        // J1.1 now has w1 (to J2.1) and w4 (to S1). Naming F1 only: w1 moves to F1, w4 goes.
        plan = planPinConnections(two, j1p1, u"Flying lead L"_s);
        QCOMPARE(plan.moves.size(), size_t(1));
        QCOMPARE(plan.moves[0].wireId, u"w1"_s);
        QCOMPARE(plan.removals, std::vector<QString>{u"w4"_s});

        // Unknown names, or the pin itself, change nothing.
        plan = planPinConnections(h, j1p1, u"S1, nowhere, J1 : 1"_s);
        QCOMPARE(plan.unknown, (QStringList{u"nowhere"_s, u"J1 : 1"_s}));
        QVERIFY(plan.isEmpty());
    }

    void queries()
    {
        const Harness h = sample();
        QCOMPARE(wiresOnConnector(h, u"j1"_s), (std::vector<QString>{u"w1"_s, u"w2"_s}));
        QCOMPARE(wiresOnConnector(h, u"j2"_s), (std::vector<QString>{u"w1"_s}));
        QCOMPARE(wiresOnPins(h, u"j1"_s, {u"j1-p2"_s}), (std::vector<QString>{u"w2"_s}));
        QCOMPARE(wiresOnSplice(h, u"s1"_s), (std::vector<QString>{u"w2"_s, u"w3"_s}));
        QCOMPARE(describeWire(h, h.wires[0]), u"5V (J1 : 1 - J2 : 1)"_s);
        QCOMPARE(describeWire(h, h.wires[2]), u"S1 - Flying lead L"_s);
    }

    void insertUpdateRemoveEmitSignals()
    {
        HarnessModel model;
        model.reset(sample());
        QSignalSpy added(&model, &HarnessModel::entityAdded);
        QSignalSpy changed(&model, &HarnessModel::entityChanged);
        QSignalSpy removed(&model, &HarnessModel::entityRemoved);
        QSignalSpy placement(&model, &HarnessModel::placementChanged);

        model.insert(connector(u"j3"_s, u"J3"_s, 1), 0);
        QCOMPARE(added.count(), 1);
        QCOMPARE(model.indexOf<Connector>(u"j3"_s), 0);

        Connector c = *model.find<Connector>(u"j3"_s);
        model.update(c); // unchanged: no signal
        QCOMPARE(changed.count(), 0);
        c.label = u"J3b"_s;
        model.update(c);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(model.find<Connector>(u"j3"_s)->label, u"J3b"_s);

        // Removing a wire keeps the free end it ended on; removing the free end drops its placement.
        model.remove<Wire>(u"w3"_s);
        QCOMPARE(removed.count(), 1);
        QVERIFY(!model.find<Wire>(u"w3"_s));
        QVERIFY(model.placement(u"f1"_s));
        model.remove<FreeEnd>(u"f1"_s);
        QVERIFY(!model.placement(u"f1"_s));

        model.remove<Splice>(u"s1"_s);
        QVERIFY(!model.placement(u"s1"_s));

        model.setPlacement(u"j1"_s, SchematicPlacement{QPointF(9, 9), true, 0, {}});
        QCOMPARE(placement.count(), 1);
        model.setPlacement(u"j1"_s, SchematicPlacement{QPointF(9, 9), true, 0, {}}); // same
        QCOMPARE(placement.count(), 1);
        model.setPlacement(u"j1"_s, std::nullopt);
        QCOMPARE(placement.count(), 2);
        QVERIFY(!model.placement(u"j1"_s));
    }

    void fragmentIncludesInternalWiresOnly()
    {
        const Harness h = sample();
        // J1 + S1: w2 (J1-S1) and w3 (S1-F1) come along, w1 (to J2) does not. F1 comes along
        // because its wire w3 starts on the copied splice.
        const Harness f = extractFragment(h, {u"j1"_s}, {u"s1"_s});
        QCOMPARE(f.connectors.size(), size_t(1));
        QCOMPARE(f.splices.size(), size_t(1));
        QCOMPARE(f.freeEnds.size(), size_t(1));
        QCOMPARE(f.wires.size(), size_t(2));
        QCOMPARE(f.wires[0].id, u"w2"_s);
        QCOMPARE(f.wires[1].id, u"w3"_s);
        QCOMPARE(f.schematic.placements.size(), size_t(3));
    }

    void assignNewIdsRewritesReferences()
    {
        Harness f = extractFragment(sample(), {u"j1"_s, u"j2"_s}, {u"s1"_s});
        assignNewIds(f);
        QSet<QString> oldIds{u"j1"_s, u"j2"_s, u"s1"_s, u"w1"_s, u"w2"_s, u"w3"_s};
        for (const Connector &c : f.connectors)
            QVERIFY(!oldIds.contains(c.id));
        const auto &w1 = f.wires[0];
        const auto &endA = std::get<PinRef>(w1.endA);
        QCOMPARE(endA.connectorId, f.connectors[0].id);
        QCOMPARE(endA.pinId, f.connectors[0].pins[0].id);
        QCOMPARE(std::get<PinRef>(w1.endB).pinId, f.connectors[1].pins[0].id);
        QCOMPARE(std::get<SpliceRef>(f.wires[1].endB).spliceId, f.splices[0].id);
        QVERIFY(f.schematic.placements.count(f.connectors[0].id));
        QVERIFY(f.schematic.placements.count(f.splices[0].id));
        QCOMPARE(std::get<FreeEndRef>(f.wires[2].endB).freeEndId, f.freeEnds[0].id);
        QVERIFY(f.freeEnds[0].id != u"f1"_s);
        QVERIFY(f.schematic.placements.count(f.freeEnds[0].id));
        QCOMPARE(f.schematic.placements.size(), size_t(3));
    }

    // pruneCables drops missing conductors, clears a missing shield and removes a cable left
    // with fewer than two conductors.
    void pruneCablesKeepsCablesValid()
    {
        Harness h = sample();
        h.cables = {cable(u"cb1"_s, u"TP"_s, {u"w1"_s, u"w2"_s, u"w3"_s}),
                    cable(u"cb2"_s, u"PAIR"_s, {u"w1"_s, u"w2"_s})};
        h.cables[0].shieldWireId = u"gone"_s;
        std::erase_if(h.wires, [](const Wire &w) { return w.id == u"w2"_s; });
        pruneCables(h);
        QCOMPARE(h.cables.size(), size_t(1)); // cb2 kept only w1
        QCOMPARE(h.cables[0].id, u"cb1"_s);
        QCOMPARE(h.cables[0].wireIds, (std::vector<QString>{u"w1"_s, u"w3"_s}));
        QVERIFY(!h.cables[0].shielded());
        QCOMPARE(cablesOfWire(h, u"w3"_s).size(), size_t(1));
        QVERIFY(cablesOfWire(h, u"w2"_s).empty());
    }

    // A copied cable keeps the conductors and shield that came along, with the new wire ids.
    void fragmentCopiesCablesOfCopiedWires()
    {
        Harness h = sample();
        // Pair w2 + w3 shielded by w1; a second cable w1 + w2.
        Cable pair = cable(u"cb1"_s, u"TP"_s, {u"w2"_s, u"w3"_s});
        pair.shieldWireId = u"w1"_s;
        h.cables = {pair, cable(u"cb2"_s, u"X"_s, {u"w1"_s, u"w2"_s})};
        // J1 + S1 copies w2 and w3 only (w1 goes to J2): cb1 loses its shield, cb2 is left
        // with one conductor and is not copied.
        Harness f = extractFragment(h, {u"j1"_s}, {u"s1"_s});
        QCOMPARE(f.cables.size(), size_t(1));
        QCOMPARE(f.cables[0].wireIds, (std::vector<QString>{u"w2"_s, u"w3"_s}));
        QVERIFY(!f.cables[0].shielded());
        assignNewIds(f);
        QVERIFY(f.cables[0].id != u"cb1"_s);
        QCOMPARE(f.cables[0].wireIds, (std::vector<QString>{f.wires[0].id, f.wires[1].id}));
        QVERIFY(!f.cables[0].shielded());

        // Copying everything keeps the shield, remapped.
        Harness all = extractFragment(h, {u"j1"_s, u"j2"_s}, {u"s1"_s});
        assignNewIds(all);
        QCOMPARE(all.cables.size(), size_t(2));
        QCOMPARE(all.cables[0].shieldWireId, all.wires[0].id);
    }

    void fillEmptyCircuitTextCopiesIntoEmptyPin()
    {
        // w1 joins J1.1 and J2.1. Text only on J1.1 -> J2.1 gets "IGN"; J1 is untouched.
        // w1 already has the name "5V", so the name stays.
        Harness h = sample();
        h.connectors[0].pins[0].circuitText = u"IGN"_s;
        const CircuitTextFill fill = fillEmptyCircuitText(h, {u"w1"_s});
        QCOMPARE(h.connectors[1].pins[0].circuitText, u"IGN"_s);
        QCOMPARE(h.connectors[0].pins[0].circuitText, u"IGN"_s);
        QCOMPARE(h.wires[0].name, u"5V"_s);
        QCOMPARE(fill.connectorIds, QSet<QString>{u"j2"_s});
        QVERIFY(fill.wireIds.isEmpty());

        // Same from the other side: text only on J2.1 -> J1.1 gets it.
        Harness h2 = sample();
        h2.connectors[1].pins[0].circuitText = u"GND"_s;
        QCOMPARE(fillEmptyCircuitText(h2, {u"w1"_s}).connectorIds, QSet<QString>{u"j1"_s});
        QCOMPARE(h2.connectors[0].pins[0].circuitText, u"GND"_s);
    }

    void fillEmptyCircuitTextNeverOverwrites()
    {
        // Both pins have text (user renamed one side): nothing changes.
        Harness h = sample();
        h.connectors[0].pins[0].circuitText = u"IGN"_s;
        h.connectors[1].pins[0].circuitText = u"IGN SW"_s;
        const Harness before = h;
        const CircuitTextFill fill = fillEmptyCircuitText(h, {u"w1"_s});
        QVERIFY(fill.connectorIds.isEmpty());
        QVERIFY(fill.wireIds.isEmpty());
        QCOMPARE(h, before);

        // Neither pin has text: nothing to copy, and the name "5V" is not pushed onto pins.
        Harness empty = sample();
        QVERIFY(fillEmptyCircuitText(empty, {u"w1"_s}).connectorIds.isEmpty());
        QCOMPARE(empty, sample());
    }

    void fillEmptyCircuitTextNamesUnnamedWire()
    {
        // w2 joins J1.2 and splice S1 and has no name: it takes "SIG" from J1.2.
        // w3 (S1 to flying lead) is in the same net through S1, so it is named "SIG" too.
        // Unknown wire ids are skipped. No pins are empty, so no connector changes.
        Harness h = sample();
        h.connectors[0].pins[1].circuitText = u"SIG"_s;
        const CircuitTextFill fill = fillEmptyCircuitText(h, {u"w2"_s, u"nope"_s});
        QCOMPARE(h.wires[1].name, u"SIG"_s);
        QCOMPARE(h.wires[2].name, u"SIG"_s);
        QCOMPARE(fill.wireIds, (QSet<QString>{u"w2"_s, u"w3"_s}));
        QVERIFY(fill.connectorIds.isEmpty());

        // No pin text anywhere in the net (w3 + w2): nothing changes.
        Harness empty = sample();
        QVERIFY(fillEmptyCircuitText(empty, {u"w3"_s}).wireIds.isEmpty());
        QCOMPARE(empty, sample());
    }

    void fillEmptyCircuitTextCrossesSplice()
    {
        // J1.2 -w2- S1 -w4- J3.1 and S1 -w5- J4.1. Text "POWER" on J1.2 only.
        // Drawing w4 (S1 to J3.1) must reach J1.2 through S1: J3.1 and J4.1 get
        // "POWER"; unnamed w2, w3, w4, w5 are named "POWER"; J1 itself is unchanged.
        Harness h = sample();
        h.connectors.push_back(connector(u"j3"_s, u"J3"_s, 1));
        h.connectors.push_back(connector(u"j4"_s, u"J4"_s, 1));
        h.wires.push_back(wire(u"w4"_s, SpliceRef{u"s1"_s}, PinRef{u"j3"_s, u"j3-p1"_s}));
        h.wires.push_back(wire(u"w5"_s, PinRef{u"j4"_s, u"j4-p1"_s}, SpliceRef{u"s1"_s}));
        h.connectors[0].pins[1].circuitText = u"POWER"_s;
        const CircuitTextFill fill = fillEmptyCircuitText(h, {u"w4"_s});
        QCOMPARE(h.connectors[2].pins[0].circuitText, u"POWER"_s);
        QCOMPARE(h.connectors[3].pins[0].circuitText, u"POWER"_s);
        QCOMPARE(fill.connectorIds, (QSet<QString>{u"j3"_s, u"j4"_s}));
        QCOMPARE(fill.wireIds, (QSet<QString>{u"w2"_s, u"w3"_s, u"w4"_s, u"w5"_s}));
        QCOMPARE(h.wires[3].name, u"POWER"_s);
        // w1 (J1.1 to J2.1) is not on S1: untouched.
        QVERIFY(h.connectors[1].pins[0].circuitText.isEmpty());

        // A renamed pin in the net is never overwritten: J3.1 "POWER B" stays, and an
        // unnamed wire on it takes its own pin's text rather than the net's.
        Harness r = sample();
        r.connectors.push_back(connector(u"j3"_s, u"J3"_s, 1));
        r.wires.push_back(wire(u"w4"_s, SpliceRef{u"s1"_s}, PinRef{u"j3"_s, u"j3-p1"_s}));
        r.connectors[0].pins[1].circuitText = u"POWER"_s;
        r.connectors[2].pins[0].circuitText = u"POWER B"_s;
        fillEmptyCircuitText(r, {u"w2"_s});
        QCOMPARE(r.connectors[2].pins[0].circuitText, u"POWER B"_s);
        QCOMPARE(r.wires[3].name, u"POWER B"_s);
        QCOMPARE(r.wires[1].name, u"POWER"_s);
    }

    void renameCircuitTextFollowsAcrossTheNet()
    {
        // J1.2 -w2- S1 -w3- flying lead, plus S1 -w4- J3.1 and S1 -w5- J4.1.
        // J1.2, J3.1 have "POWER"; J4.1 was renamed "POWER B"; w2, w4 are named "POWER",
        // w5 "AUX", w3 is unnamed. Renaming "POWER" to "12V+" from w2:
        // J1.2 and J3.1 -> "12V+" (connectors j1, j3); J4.1 keeps "POWER B";
        // w2, w4 -> "12V+"; w5 keeps "AUX"; unnamed w3 stays unnamed.
        Harness h = sample();
        h.connectors.push_back(connector(u"j3"_s, u"J3"_s, 1));
        h.connectors.push_back(connector(u"j4"_s, u"J4"_s, 1));
        h.wires.push_back(wire(u"w4"_s, SpliceRef{u"s1"_s}, PinRef{u"j3"_s, u"j3-p1"_s}));
        h.wires.push_back(wire(u"w5"_s, PinRef{u"j4"_s, u"j4-p1"_s}, SpliceRef{u"s1"_s}));
        h.connectors[0].pins[1].circuitText = u"POWER"_s;
        h.connectors[2].pins[0].circuitText = u"POWER"_s;
        h.connectors[3].pins[0].circuitText = u"POWER B"_s;
        h.wires[1].name = u"POWER"_s;
        h.wires[3].name = u"POWER"_s;
        h.wires[4].name = u"AUX"_s;
        const CircuitTextFill fill = renameCircuitText(h, {u"w2"_s}, u"POWER"_s, u"12V+"_s);
        QCOMPARE(h.connectors[0].pins[1].circuitText, u"12V+"_s);
        QCOMPARE(h.connectors[2].pins[0].circuitText, u"12V+"_s);
        QCOMPARE(h.connectors[3].pins[0].circuitText, u"POWER B"_s);
        QCOMPARE(h.wires[1].name, u"12V+"_s);
        QCOMPARE(h.wires[3].name, u"12V+"_s);
        QCOMPARE(h.wires[4].name, u"AUX"_s);
        QVERIFY(h.wires[2].name.isEmpty());
        QCOMPARE(fill.connectorIds, (QSet<QString>{u"j1"_s, u"j3"_s}));
        QCOMPARE(fill.wireIds, (QSet<QString>{u"w2"_s, u"w4"_s}));
        // w1 (J1.1 to J2.1) is not on S1: untouched.
        QCOMPARE(h.wires[0].name, u"5V"_s);

        // Empty or equal texts rename nothing.
        const Harness before = h;
        QVERIFY(renameCircuitText(h, {u"w2"_s}, u"12V+"_s, {}).wireIds.isEmpty());
        QVERIFY(renameCircuitText(h, {u"w2"_s}, {}, u"X"_s).wireIds.isEmpty());
        QVERIFY(renameCircuitText(h, {u"w2"_s}, u"12V+"_s, u"12V+"_s).wireIds.isEmpty());
        QCOMPARE(h, before);
    }
};

QTEST_GUILESS_MAIN(TestModelOps)
#include "tst_modelops.moc"
