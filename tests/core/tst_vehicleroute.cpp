// SPDX-License-Identifier: GPL-3.0-or-later
#include "SampleHarness.h"
#include "calc/VehicleRoute.h"
#include "calc/WireLength.h"
#include "model/Library.h"

#include <QFile>
#include <QTest>

#include <cmath>

using namespace tbh;
using namespace tbh::calc;
using namespace tbh::testing;
using namespace Qt::StringLiterals;
using vehicle::Vec3;

namespace {

// The demo body: made-up geometry. Its firewall is the plane x = 1000 from y -800 to 800
// and z 250 to 950; its floor pan the plane z = 250 from x 1000 to 3300.
vehicle::Package demoBody()
{
    QFile file(QStringLiteral(TBH_SOURCE_DIR "/resources/vehicles/demo-body.json"));
    if (!file.open(QIODevice::ReadOnly))
        qFatal("demo-body.json missing");
    QString error;
    auto p = vehicle::readPackage(file.readAll(), &error);
    if (!p)
        qFatal("%s", qPrintable(error));
    return *p;
}

vehicle::Panel panel(const vehicle::Package &p, const QString &id)
{
    for (const vehicle::Panel &x : p.panels) {
        if (x.id == id)
            return x;
    }
    qFatal("no panel %s", qPrintable(id));
}

bool near(const Vec3 &a, const Vec3 &b, double tolerance = 1e-6)
{
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}

// Two layout points, n1 in the front compartment and n2 in the cabin, joined by s1.
Harness twoPoints()
{
    Harness h;
    h.layoutNodes = {node(u"n1"_s, LayoutNodeType::Branch, {}), node(u"n2"_s, LayoutNodeType::Branch, {})};
    h.layoutSegments = {segment(u"s1"_s, u"n1"_s, u"n2"_s, 0)};
    h.layoutSegments[0].label = u"Main"_s;
    return h;
}

} // namespace

class TestVehicleRoute : public QObject
{
    Q_OBJECT

private slots:
    void routeNeedsBothEndsAndAddsUp()
    {
        Harness h = twoPoints();
        QVERIFY(!segmentRoute3d(h, h.layoutSegments[0]));
        h.layoutNodes[0].vehiclePos = Vec3{0, 0, 0};
        QVERIFY(!segmentLength3dMm(h, h.layoutSegments[0])); // one end placed: no route yet
        h.layoutNodes[1].vehiclePos = Vec3{300, 400, 0};
        QCOMPARE(*segmentLength3dMm(h, h.layoutSegments[0]), 500.0); // 3-4-5
        h.layoutSegments[0].vehiclePath = {{300, 0, 0}};
        QCOMPARE(segmentRoute3d(h, h.layoutSegments[0])->size(), size_t(3));
        QCOMPARE(*segmentLength3dMm(h, h.layoutSegments[0]), 700.0); // 300 then 400
    }

    void cutAndInsertAlongARoute()
    {
        const std::vector<Vec3> route{{0, 0, 0}, {300, 0, 0}, {300, 400, 0}};
        RouteCut c = cutRoute(route, 100);
        QVERIFY(near(c.at, {100, 0, 0}));
        QCOMPARE(c.before, size_t(1)); // only the start comes before it
        c = cutRoute(route, 500);
        QVERIFY(near(c.at, {300, 200, 0}));
        QCOMPARE(c.before, size_t(2));
        QVERIFY(near(cutRoute(route, 5000).at, {300, 400, 0})); // clamped to the end
        QVERIFY(near(cutRoute(route, -5).at, {0, 0, 0}));

        // A new point goes where it adds the least length: index into the route points.
        QCOMPARE(routeInsertIndex(route, {150, -10, 0}), size_t(0)); // on the first run
        QCOMPARE(routeInsertIndex(route, {310, 300, 0}), size_t(1)); // on the second
    }

    void runsThroughPanelsAndRays()
    {
        const vehicle::Package body = demoBody();
        const vehicle::Panel firewall = panel(body, u"firewall"_s);
        const Vec3 n = panelNormal(body, firewall);
        QVERIFY(std::abs(std::abs(n.x) - 1) < 1e-9 && std::abs(n.y) < 1e-9 && std::abs(n.z) < 1e-9);
        // Straight through the middle.
        const auto at = runThroughPanel(body, firewall, {500, 0, 600}, {1500, 0, 600});
        QVERIFY(at && near(*at, {1000, 0, 600}));
        // Over the top of it, beside it, or stopping short: no crossing.
        QVERIFY(!runThroughPanel(body, firewall, {500, 0, 1200}, {1500, 0, 1200}));
        QVERIFY(!runThroughPanel(body, firewall, {500, 900, 600}, {1500, 900, 600}));
        QVERIFY(!runThroughPanel(body, firewall, {500, 0, 600}, {990, 0, 600}));
        // An end placed against the panel (within 5 mm) is not a crossing.
        QVERIFY(!runThroughPanel(body, firewall, {500, 0, 600}, {1004, 0, 600}));
        QVERIFY(runThroughPanel(body, firewall, {500, 0, 600}, {1006, 0, 600}));

        // A ray from the front, looking rearward, meets the firewall 1000 mm on.
        const auto t = rayToPanel(body, firewall, {0, 0, 600}, {1, 0, 0});
        QVERIFY(t && std::abs(*t - 1000) < 1e-9);
        QVERIFY(!rayToPanel(body, firewall, {0, 0, 600}, {-1, 0, 0})); // behind
        QVERIFY(!rayToPanel(body, firewall, {0, 0, 2000}, {1, 0, 0})); // above it
    }

    void crossingsUnlessGrommetedOrEndingAtThePanel()
    {
        const vehicle::Package body = demoBody();
        Harness h = twoPoints();
        h.layoutNodes[0].vehiclePos = Vec3{500, 0, 600};
        h.layoutNodes[1].vehiclePos = Vec3{1500, 0, 600};
        std::vector<PanelCrossing> crossings = panelCrossings(h, body);
        QCOMPARE(crossings.size(), size_t(1));
        QCOMPARE(crossings[0].segmentId, u"s1"_s);
        QCOMPARE(crossings[0].panelId, u"firewall"_s);
        QVERIFY(near(crossings[0].at, {1000, 0, 600}));
        QCOMPARE(crossings[0].alongMm, 500.0);

        // Routed through the firewall, down through the floor pan and back up: each panel
        // counts once for the segment, at its first crossing, in route order.
        h.layoutSegments[0].vehiclePath = {{900, 0, 600}, {1200, 0, 600}, {1200, 0, 100}, {1500, 0, 100}};
        crossings = segmentCrossings(h, h.layoutSegments[0], body);
        QCOMPARE(crossings.size(), size_t(2));
        QCOMPARE(crossings[0].panelId, u"firewall"_s);
        QCOMPARE(crossings[0].alongMm, 400.0 + 100); // 500 -> 900 -> 1000
        QCOMPARE(crossings[1].panelId, u"floor"_s);
        QCOMPARE(crossings[1].alongMm, 700.0 + 350); // ... 1200, then down 350 to z 250
        QCOMPARE(panelCrossings(h, body).size(), size_t(2));

        // A grommet in the firewall: only the floor is left.
        h.layoutSegments[0].grommetPanels = {u"firewall"_s};
        crossings = panelCrossings(h, body);
        QCOMPARE(crossings.size(), size_t(1));
        QCOMPARE(crossings[0].panelId, u"floor"_s);

        // As problems: only with the vehicle package given.
        const Library library;
        auto count = [](const std::vector<Problem> &problems) {
            return std::count_if(problems.begin(), problems.end(),
                                 [](const Problem &p) { return p.kind == Problem::Kind::PanelCrossing; });
        };
        QCOMPARE(count(findProblems(h, library)), 0);
        const std::vector<Problem> problems = findProblems(h, library, &body);
        QCOMPARE(count(problems), 1);
        for (const Problem &p : problems) {
            if (p.kind != Problem::Kind::PanelCrossing)
                continue;
            QCOMPARE(p.itemId, u"s1"_s);
            QCOMPARE(p.severity, Problem::Severity::Error);
            QVERIFY2(p.message.contains(u"Main"_s) && p.message.contains(u"Floor pan"_s), qPrintable(p.message));
        }
    }
};

QTEST_GUILESS_MAIN(TestVehicleRoute)
#include "tst_vehicleroute.moc"
