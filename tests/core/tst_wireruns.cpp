// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/WireRuns.h"

#include <QTest>

#include <cmath>

using namespace tbh::calc;
using namespace Qt::StringLiterals;

namespace {

RunWire wire(const QString &id, QPointF a, QPointF b, bool move = true, qreal x = 0)
{
    return RunWire{id, a, b, {}, x, move};
}

const PlacedRun &find(const std::vector<PlacedRun> &runs, const QString &id)
{
    for (const PlacedRun &r : runs) {
        if (r.wireId == id)
            return r;
    }
    qFatal("no run for %s", qPrintable(id));
}

} // namespace

class TestWireRuns : public QObject
{
    Q_OBJECT

private slots:
    // Halfway (x 200) runs through the item. Its outline already includes the clearance, so a
    // run along its edge is clear: 150 and 250 are equally close, and the first wins.
    void runStepsAroundAnItem()
    {
        const auto runs = untangleRuns({wire(u"w"_s, {0, 0}, {400, 200})},
                                       {{u"S1"_s, QRectF(QPointF(150, 50), QPointF(250, 150))}});
        QCOMPARE(runs.size(), size_t(1));
        QCOMPARE(runs[0].x, 150.0);
        QVERIFY(runs[0].crosses.isEmpty());
        QVERIFY(!runs[0].touches);
    }

    // With nothing in the way the run stays halfway.
    void clearWireStaysHalfway()
    {
        const auto runs = untangleRuns({wire(u"w"_s, {0, 0}, {400, 200})}, {});
        QCOMPARE(runs[0].x, 200.0);
    }

    // The items at a wire's own ends are not obstacles to it.
    void ownEndItemsAreNotObstacles()
    {
        RunWire w = wire(u"w"_s, {0, 0}, {400, 200});
        w.ends = {u"J1"_s};
        const auto runs = untangleRuns({w}, {{u"J1"_s, QRectF(-20, -20, 300, 300)}});
        QCOMPARE(runs[0].x, 200.0);
        QVERIFY(runs[0].crosses.isEmpty());
    }

    // Two wires' runs never share a line, whatever their circuits: the taller is placed first
    // at halfway, the other moves a full kRunGap away.
    void wiresKeepApart()
    {
        const auto runs = untangleRuns(
            {wire(u"short"_s, {0, 100}, {400, 200}), wire(u"tall"_s, {0, 0}, {400, 300})}, {});
        QCOMPARE(runs[0].wireId, u"tall"_s);
        QCOMPARE(find(runs, u"tall"_s).x, 200.0);
        QCOMPARE(find(runs, u"short"_s).x, 190.0);
        QVERIFY(!find(runs, u"short"_s).touches);
    }

    // A horizontal leg within kLegGap of another wire's leg must end kLegReach short of it:
    // the fixed wire's leg spans x 300-400 at y 0, so this wire's leg at y 4 (running in from
    // x 600) has to turn at 480 or later. The fixed wire is not in the result.
    void legsKeepTheirReachFromOtherCircuits()
    {
        const auto runs = untangleRuns(
            {wire(u"fixed"_s, {300, 0}, {500, 200}, false, 400), wire(u"w"_s, {600, 4}, {100, 300})},
            {});
        QCOMPARE(runs.size(), size_t(1));
        QCOMPARE(runs[0].wireId, u"w"_s);
        QCOMPARE(runs[0].x, 480.0);
        QVERIFY(!runs[0].touches);
    }

    // Two wires on one pin leave the same turn point: their first legs may share a line, but
    // their runs still keep apart.
    void wiresOnOnePinShareOnlyTheirFirstLeg()
    {
        const auto runs = untangleRuns(
            {wire(u"tall"_s, {0, 0}, {400, 300}), wire(u"short"_s, {0, 0}, {400, 200})}, {});
        QCOMPARE(find(runs, u"tall"_s).x, 200.0);
        QCOMPARE(find(runs, u"short"_s).x, 190.0);
        QVERIFY(!find(runs, u"short"_s).touches);
    }

    // Three wires leaving a splice bar's entries (20 apart) to three pins, two of them level
    // with each other's run: no run within kRunGap of another where their heights overlap.
    void splicebarEntriesKeepWiresApart()
    {
        const std::vector<RunWire> wires{wire(u"w2"_s, {21, -20}, {600, 60}), wire(u"w4"_s, {21, 0}, {600, 80}),
                                         wire(u"w6"_s, {21, 20}, {600, 100})};
        const auto runs = untangleRuns(wires, {});
        for (const PlacedRun &r : runs)
            QVERIFY2(!r.touches, qPrintable(r.wireId));
        // All three runs overlap in height, so all three x differ by a full gap.
        for (const char *p : {"w2", "w4"}) {
            for (const char *q : {"w4", "w6"}) {
                if (qstrcmp(p, q) != 0)
                    QVERIFY(std::abs(find(runs, QString::fromLatin1(p)).x - find(runs, QString::fromLatin1(q)).x)
                            >= kRunGap);
            }
        }
    }

    // A wire into a splice from the left and one out of its bar on the right, level with each
    // other: they meet across the splice, which is how a splice is drawn, not a touch. The same
    // two legs from different items would be.
    void legsMeetAcrossTheirOwnSplice()
    {
        RunWire in = wire(u"in"_s, {-300, 0}, {-600, 100});
        RunWire out = wire(u"out"_s, {-263, 0}, {200, 60});
        in.ends = {u"SP"_s, u"J1"_s};
        out.ends = {u"SP"_s, u"J2"_s};
        auto runs = untangleRuns({in, out}, {});
        QVERIFY(!find(runs, u"in"_s).touches && !find(runs, u"out"_s).touches);
        out.ends = {u"SP2"_s, u"J2"_s};
        runs = untangleRuns({in, out}, {});
        QVERIFY(find(runs, u"out"_s).touches); // 37 px apart at one height: no run can help
    }

    // When nothing clears an item, the crossing is reported, not hidden.
    void unavoidableCrossingIsReported()
    {
        const auto runs = untangleRuns({wire(u"w"_s, {0, 0}, {400, 200})},
                                       {{u"BIG"_s, QRectF(-1000, -1000, 3000, 3000)}});
        QCOMPARE(runs[0].crosses, QStringList{u"BIG"_s});
    }
};

QTEST_GUILESS_MAIN(TestWireRuns)
#include "tst_wireruns.moc"
