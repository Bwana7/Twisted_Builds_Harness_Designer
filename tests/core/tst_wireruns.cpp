// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/WireRuns.h"

#include <QTest>

#include <cmath>

using namespace tbh::calc;
using namespace Qt::StringLiterals;

namespace {

RunWire wire(const QString &id, const QString &net, QPointF a, QPointF b, bool move = true, qreal x = 0)
{
    return RunWire{id, net, a, b, {}, x, move};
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
        const auto runs = untangleRuns({wire(u"w"_s, u"n"_s, {0, 0}, {400, 200})},
                                       {{u"S1"_s, QRectF(QPointF(150, 50), QPointF(250, 150))}});
        QCOMPARE(runs.size(), size_t(1));
        QCOMPARE(runs[0].x, 150.0);
        QVERIFY(runs[0].crosses.isEmpty());
        QVERIFY(!runs[0].touches);
    }

    // With nothing in the way the run stays halfway.
    void clearWireStaysHalfway()
    {
        const auto runs = untangleRuns({wire(u"w"_s, u"n"_s, {0, 0}, {400, 200})}, {});
        QCOMPARE(runs[0].x, 200.0);
    }

    // The items at a wire's own ends are not obstacles to it.
    void ownEndItemsAreNotObstacles()
    {
        RunWire w = wire(u"w"_s, u"n"_s, {0, 0}, {400, 200});
        w.ends = {u"J1"_s};
        const auto runs = untangleRuns({w}, {{u"J1"_s, QRectF(-20, -20, 300, 300)}});
        QCOMPARE(runs[0].x, 200.0);
        QVERIFY(runs[0].crosses.isEmpty());
    }

    // Two circuits' runs never share a line: the taller is placed first at halfway, the other
    // moves a full kRunGap away.
    void differentNetsKeepApart()
    {
        const auto runs = untangleRuns(
            {wire(u"short"_s, u"b"_s, {0, 100}, {400, 200}), wire(u"tall"_s, u"a"_s, {0, 0}, {400, 300})}, {});
        QCOMPARE(runs[0].wireId, u"tall"_s);
        QCOMPARE(find(runs, u"tall"_s).x, 200.0);
        QCOMPARE(find(runs, u"short"_s).x, 190.0);
        QVERIFY(!find(runs, u"short"_s).touches);
    }

    // A horizontal leg within kLegGap of another circuit's leg must end kLegReach short of it:
    // the fixed wire's leg spans x 300-400 at y 0, so this wire's leg at y 4 (running in from
    // x 600) has to turn at 480 or later. The fixed wire is not in the result.
    void legsKeepTheirReachFromOtherCircuits()
    {
        const auto runs = untangleRuns(
            {wire(u"fixed"_s, u"a"_s, {300, 0}, {500, 200}, false, 400), wire(u"w"_s, u"b"_s, {600, 4}, {100, 300})},
            {});
        QCOMPARE(runs.size(), size_t(1));
        QCOMPARE(runs[0].wireId, u"w"_s);
        QCOMPARE(runs[0].x, 480.0);
        QVERIFY(!runs[0].touches);
    }

    // When nothing clears an item, the crossing is reported, not hidden.
    void unavoidableCrossingIsReported()
    {
        const auto runs = untangleRuns({wire(u"w"_s, u"n"_s, {0, 0}, {400, 200})},
                                       {{u"BIG"_s, QRectF(-1000, -1000, 3000, 3000)}});
        QCOMPARE(runs[0].crosses, QStringList{u"BIG"_s});
    }
};

QTEST_GUILESS_MAIN(TestWireRuns)
#include "tst_wireruns.moc"
