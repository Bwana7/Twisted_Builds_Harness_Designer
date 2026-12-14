// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/VehiclePackage.h"

#include <QFile>
#include <QTest>

using namespace tbh::vehicle;
using namespace Qt::StringLiterals;

namespace {

Package small()
{
    Package p;
    p.id = u"test"_s;
    p.make = u"Make"_s;
    p.model = u"Model"_s;
    p.bodyStyle = u"coupe"_s;
    p.yearFrom = 1967;
    p.yearTo = 1969;
    p.sources = {Source{u"m"_s, u"Shop manual"_s, u"p. 3-5"_s}};
    p.points = {RefPoint{u"a"_s, u"A"_s, {0, 0, 0}, Status::Verify, u"m"_s, {}},
                RefPoint{u"b"_s, u"B"_s, {1000, 0, 0}, Status::Confirmed, {}, u"measured"_s},
                RefPoint{u"c"_s, u"C"_s, {1000, 500, 0}, Status::Verify, u"m"_s, {}}};
    p.panels = {Panel{u"floor"_s, u"Floor"_s, u"Underbody"_s, {u"a"_s, u"b"_s, u"c"_s}, Status::Verify, u"m"_s}};
    p.parts = {Part{u"bat"_s, u"Battery"_s, {}, {100, 200, 300}, {50, 60, 70}, Status::Verify, u"m"_s}};
    p.looms = {Loom{u"l"_s, u"Front"_s, {{0, 0, 0}, {0, 0, 900}}, Status::Verify, u"m"_s}};
    p.connectors = {ConnectorSite{u"c1"_s, u"Bulkhead"_s, u"Packard"_s, {10, 20, 30}, Status::Verify, u"m"_s}};
    p.skins = {Skin{u"s"_s, u"Body exterior"_s, {{0, -600, 100}, {1200, -600, 100}, {1200, 600, 1000.5}, {0, 600, 100}},
                    {{0, 1, 2}, {0, 2, 3}}, Status::Verify, u"m"_s}};
    return p;
}

} // namespace

class TestVehiclePackage : public QObject
{
    Q_OBJECT

private slots:
    void roundTripAndSummary()
    {
        const Package p = small();
        QString error;
        const auto back = readPackage(writePackage(p), &error);
        QVERIFY2(back, qPrintable(error));
        QVERIFY(*back == p);
        QCOMPARE(p.title(), u"1967-69 Make Model coupe"_s);
        QCOMPARE(p.statusCounts(), (std::pair{7, 1})); // 3 points (1 confirmed), panel, part, loom, site, skin
        const auto [lo, hi] = p.bounds();
        QCOMPARE(lo, (Vec3{0, -600, 0})); // the skin is the widest
        QCOMPARE(hi, (Vec3{1200, 600, 1000.5}));
        QVERIFY(writePackage(p).contains(R"("vertices": [)")); // a flat list, not one array per vertex

        Package bare = small();
        bare.skins.clear();
        QVERIFY(!writePackage(bare).contains("skins")); // older files stay as they were
    }

    void badPackagesAreRejected()
    {
        auto rejected = [](const QByteArray &json, const QString &expect) {
            QString error;
            const bool ok = readPackage(json, &error).has_value();
            if (ok || !error.contains(expect))
                qWarning() << error;
            return !ok && error.contains(expect);
        };
        QVERIFY(rejected("{ nope", u"not valid JSON"_s));
        QVERIFY(rejected(R"({"name":"x"})", u"missing \"id\""_s));
        QVERIFY(rejected(R"({"id":"x","formatVersion":9})", u"format 9"_s));
        QVERIFY(rejected(R"({"id":"x","points":[{"id":"a","mm":[0,0]}]})", u"points[0].mm"_s));
        QVERIFY(rejected(R"({"id":"x","points":[{"id":"a","mm":[0,0,0]},{"id":"a","mm":[1,0,0]}]})", u"Duplicate point"_s));
        QVERIFY(rejected(R"({"id":"x","points":[{"id":"a","mm":[0,0,0]}],"panels":[{"id":"p","points":["a","z","a"]}]})",
                         u"panels[0].points[1]"_s));
        QVERIFY(rejected(R"({"id":"x","points":[{"id":"a","mm":[0,0,0]}],"panels":[{"id":"p","points":["a","a"]}]})",
                         u"3 or more"_s));
        QVERIFY(rejected(R"({"id":"x","points":[{"id":"a","mm":[0,0,0],"source":"nope"}]})", u"source \"nope\""_s));
        QVERIFY(rejected(R"({"id":"x","points":[{"id":"a","mm":[0,0,0],"status":"maybe"}]})", u"\"maybe\""_s));
        QVERIFY(rejected(R"({"id":"x","looms":[{"id":"l","path":[[0,0,0]]}]})", u"2 or more path points"_s));
        QVERIFY(rejected(R"({"id":"x","parts":[{"id":"b","center":[0,0,0],"size":[1,0,1]}]})", u"positive"_s));
        QVERIFY(rejected(R"({"id":"x","skins":[{"id":"s","vertices":[0,0,0,1,0],"triangles":[0,0,0]}]})",
                         u"x, y and z"_s));
        QVERIFY(rejected(R"({"id":"x","skins":[{"id":"s","vertices":[0,0,0,1,0,0,0,1,0],"triangles":[0,1,3]}]})",
                         u"skins[0].triangles[2]"_s));
        QVERIFY(rejected(R"({"id":"x","skins":[{"id":"s","vertices":[0,0,0,1,0,0,0,1,0],"triangles":[0,1.5,2]}]})",
                         u"skins[0].triangles[1]"_s));
        QVERIFY(rejected(R"({"id":"x","skins":[{"id":"s","vertices":[0,0,0,1,0,0,0,1,0]}]})", u"1 or more triangles"_s));
        QVERIFY(rejected(R"({"id":"x","skins":[{"id":"s","vertices":[0,0,0,1,0,0,0,1,0],"triangles":[0,1,2]},)"
                         R"({"id":"s","vertices":[0,0,0,1,0,0,0,1,0],"triangles":[0,1,2]}]})",
                         u"Duplicate skin"_s));
    }

    void shippedDemoBodyLoadsAndSaysSo()
    {
        QFile file(QStringLiteral(TBH_SOURCE_DIR "/resources/vehicles/demo-body.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString error;
        const auto demo = readPackage(file.readAll(), &error);
        QVERIFY2(demo, qPrintable(error));
        QVERIFY(demo->demo);
        QVERIFY(demo->sources.front().detail.contains(u"Not a real vehicle"_s));
        QCOMPARE(demo->statusCounts().second, 0); // nothing in it is confirmed
        QVERIFY(demo->panels.size() >= 10);
    }
};

QTEST_GUILESS_MAIN(TestVehiclePackage)
#include "tst_vehiclepackage.moc"
