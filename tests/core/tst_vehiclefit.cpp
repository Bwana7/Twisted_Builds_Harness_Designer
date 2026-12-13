// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/VehicleFit.h"
#include "calc/WireLength.h"
#include "model/Library.h"

#include <QTest>

#include <cmath>

using namespace tbh;
using namespace tbh::calc;
using namespace Qt::StringLiterals;
using vehicle::Vec3;

namespace {

bool near(const Vec3 &a, const Vec3 &b, double tolerance = 1e-6)
{
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}

ComponentPort port(const QString &id, const QString &connector)
{
    ComponentPort p;
    p.id = id;
    p.name = id;
    p.connectorId = connector;
    return p;
}

// A 200 x 100 x 40 box (made-up test numbers) with two connector ports.
Component ecuBox()
{
    Component c;
    c.id = u"ecu"_s;
    c.name = u"ECU"_s;
    c.sizeMm = {200, 100, 40};
    c.ports = {port(u"p1"_s, u"main"_s), port(u"p2"_s, u"aux"_s)};
    return c;
}

} // namespace

class TestVehicleFit : public QObject
{
    Q_OBJECT

private slots:
    void axesFromWhereItMounts()
    {
        Vec3 axes[3];
        // On a floor: length along the vehicle's x.
        componentAxes({0, 0, 1}, 0, axes);
        QVERIFY(near(axes[0], {1, 0, 0}) && near(axes[1], {0, 1, 0}) && near(axes[2], {0, 0, 1}));
        // On a firewall facing forward (-x): length runs level, across the car.
        componentAxes({-1, 0, 0}, 0, axes);
        QVERIFY(near(axes[2], {-1, 0, 0}));
        QVERIFY(std::abs(axes[0].z) < 1e-9); // level
        QVERIFY(std::abs(std::abs(axes[0].y) - 1) < 1e-9);
        // Turned 90 degrees on the floor: length along y.
        componentAxes({0, 0, 1}, 90, axes);
        QVERIFY(near(axes[0], {0, 1, 0}, 1e-9) && near(axes[1], {-1, 0, 0}, 1e-9));
    }

    void portsSitOnTheirFaces()
    {
        Component c = ecuBox();
        QVERIFY(componentPortPoints(c).empty()); // not placed
        // Set on a floor at z 450: its center is half its height up.
        c.vehiclePos = componentCenterOn(c.sizeMm, {500, 0, 450}, {0, 0, 1});
        QVERIFY(near(*c.vehiclePos, {500, 0, 470}));
        // No face known: the end (+x) at x 600, spread across the 100 mm width, mid height.
        std::vector<Vec3> at = componentPortPoints(c);
        QCOMPARE(at.size(), size_t(2));
        QVERIFY(near(at[0], {600, -25, 470}));
        QVERIFY(near(at[1], {600, 25, 470}));
        // Both on the top, spread along the length.
        c.ports[0].face = c.ports[1].face = ComponentFace::Top;
        at = componentPortPoints(c);
        QVERIFY(near(at[0], {450, 0, 490}) && near(at[1], {550, 0, 490}));
        // One on each end, at spots given: across the width and up from the face's center.
        c.ports[0].face = ComponentFace::End;
        c.ports[0].acrossMm = 30;
        c.ports[0].upMm = -5;
        c.ports[1].face = ComponentFace::OtherEnd;
        c.ports[1].acrossMm = -10;
        at = componentPortPoints(c);
        QVERIFY(near(at[0], {600, 30, 465}));
        QVERIFY(near(at[1], {400, -10, 470}));
        // Sides: along the length and up; the bottom: along and across.
        c.ports[0].face = ComponentFace::OtherSide;
        c.ports[1].face = ComponentFace::Bottom;
        c.ports[1].upMm = 20;
        at = componentPortPoints(c);
        QVERIFY(near(at[0], {530, -50, 465}));
        QVERIFY(near(at[1], {490, 20, 450}));
    }

    void acrossRightIsYourRightFacingTheFace()
    {
        // Facing a face from outside with its up axis up, your right is up x outward.
        Vec3 axes[3];
        componentAxes({0, 0, 1}, 30, axes);
        for (ComponentFace face : {ComponentFace::End, ComponentFace::OtherEnd, ComponentFace::Side,
                                   ComponentFace::OtherSide, ComponentFace::Top, ComponentFace::Bottom}) {
            const FaceAxes f = faceAxes(face);
            const Vec3 &o = axes[f.out];
            const Vec3 outward{o.x * f.sign, o.y * f.sign, o.z * f.sign};
            const Vec3 &u = axes[f.up];
            const Vec3 right{u.y * outward.z - u.z * outward.y, u.z * outward.x - u.x * outward.z,
                             u.x * outward.y - u.y * outward.x};
            const Vec3 &a = axes[f.across];
            QCOMPARE(right.x * a.x + right.y * a.y + right.z * a.z, f.acrossRight);
        }
    }

    void boxesThatRunIntoEachOther()
    {
        Box a;
        a.center = {0, 0, 0};
        a.half = {100, 50, 20};
        Box b = a;
        b.center = {150, 0, 0}; // overlaps 50 mm in x
        QVERIFY(boxesOverlap(a, b));
        b.center = {200, 0, 0}; // faces touch: mounted against it, not into it
        QVERIFY(!boxesOverlap(a, b));
        b.center = {300, 0, 0};
        QVERIFY(!boxesOverlap(a, b));
        // A 100 mm square turned 45 degrees off a's corner (100, 50): its near edge is the line
        // x + y = cx + cy - 70.7. At (105, 55) that is 89.3, short of the corner's 150: overlap.
        Component turned = ecuBox();
        turned.sizeMm = {100, 100, 40};
        turned.vehiclePos = Vec3{105, 55, 0};
        turned.turnDeg = 45;
        QVERIFY(boxesOverlap(a, *componentBox(turned)));
        // At (140, 100) the edge is at 169.3: clear, though its x and y spans both overlap a's.
        turned.vehiclePos = Vec3{140, 100, 0};
        QVERIFY(!boxesOverlap(a, *componentBox(turned)));
    }

    void raysThroughBoxes()
    {
        Box b;
        b.center = {1000, 0, 0};
        b.half = {100, 50, 50};
        const auto hit = rayThroughBox(b, {0, 0, 0}, {1, 0, 0});
        QVERIFY(hit);
        QCOMPARE(hit->first.t, 900.0);
        QVERIFY(near(hit->first.normal, {-1, 0, 0}));
        QCOMPARE(hit->second.t, 1100.0);
        QVERIFY(near(hit->second.normal, {1, 0, 0}));
        QVERIFY(!rayThroughBox(b, {0, 0, 0}, {0, 1, 0}));
        QVERIFY(!rayThroughBox(b, {0, 200, 0}, {1, 0, 0}));
    }

    void clashesAndConnectorProblems()
    {
        vehicle::Package body;
        vehicle::Part heater;
        heater.id = u"heater"_s;
        heater.name = u"Heater box"_s;
        heater.center = {1090, 300, 700};
        heater.size = {160, 300, 250};
        body.parts = {heater};
        Harness h;
        Connector main, aux;
        main.id = u"main"_s;
        main.label = u"ECU-MAIN"_s;
        aux.id = u"aux"_s;
        aux.label = u"MS3X"_s;
        h.connectors = {main, aux};
        Component ecu = ecuBox();
        ecu.vehiclePos = Vec3{1090, 300, 600}; // inside the heater box
        h.components = {ecu};
        std::vector<ComponentClash> clashes = componentClashes(h, &body);
        QCOMPARE(clashes.size(), size_t(1));
        QCOMPARE(clashes[0].otherId, u"heater"_s);
        QVERIFY(clashes[0].factoryPart);
        QVERIFY(componentClashes(h, nullptr).empty()); // no vehicle: nothing to run into

        // A second box on top of the first, and one of the ECU's connectors listed on it too.
        Component pdm = ecuBox();
        pdm.id = u"pdm"_s;
        pdm.name = u"PDM"_s;
        pdm.ports = {port(u"p1"_s, u"aux"_s), port(u"p2"_s, u"gone"_s), port(u"p3"_s, {})};
        pdm.vehiclePos = Vec3{1090, 300, 620};
        h.components.push_back(pdm);
        const Library library;
        int clash = 0, connector = 0;
        QStringList messages;
        for (const Problem &p : findProblems(h, library, &body)) {
            if (p.kind == Problem::Kind::ComponentClash) {
                ++clash;
                QCOMPARE(p.severity, Problem::Severity::Warning);
            } else if (p.kind == Problem::Kind::ComponentConnector) {
                ++connector;
                messages << p.message;
            }
        }
        QCOMPARE(clash, 3); // ECU and PDM into the heater, and into each other
        QCOMPARE(connector, 2);
        QVERIFY2(messages.join(u'\n').contains(u"MS3X is on both ECU and PDM"_s), qPrintable(messages.join(u'\n')));
        QVERIFY(messages.join(u'\n').contains(u"not in the harness"_s));
    }
};

QTEST_GUILESS_MAIN(TestVehicleFit)
#include "tst_vehiclefit.moc"
