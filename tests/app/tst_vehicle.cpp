// SPDX-License-Identifier: GPL-3.0-or-later
#include "Document.h"
#include "calc/VehicleRoute.h"
#include "calc/WireLength.h"
#include "layout/LayoutView.h"
#include "ui/BulkheadDialog.h"
#include "SelectionModel.h"
#include "vehicle/SoftRenderer.h"
#include "vehicle/VehicleView.h"

#include <QApplication>
#include <QLabel>
#include <QSignalSpy>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTest>
#include <QUndoStack>

using namespace tbh;
using namespace tbh::app;
using namespace Qt::StringLiterals;

namespace {

// Looking down the -z axis at the origin from z = 10: x right, y up on screen.
QMatrix4x4 topDown(const QSize &size)
{
    QMatrix4x4 projection, view;
    projection.perspective(60, float(size.width()) / float(size.height()), 0.1f, 100);
    view.lookAt(QVector3D(0, 0, 10), QVector3D(0, 0, 0), QVector3D(0, 1, 0));
    return projection * view;
}

int countColor(const QImage &image, QColor want, int tolerance = 40)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (std::abs(c.red() - want.red()) + std::abs(c.green() - want.green()) + std::abs(c.blue() - want.blue())
                <= tolerance)
                ++n;
        }
    }
    return n;
}

int countNot(const QImage &image, QColor background)
{
    return image.width() * image.height() - countColor(image, background, 3);
}

bool near(const vehicle::Vec3 &a, const vehicle::Vec3 &b, double tolerance = 1.0)
{
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}

double distance(const vehicle::Vec3 &a, const vehicle::Vec3 &b)
{
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

int crossingProblems(const Harness &h, const Library &library, const vehicle::Package *package)
{
    int n = 0;
    for (const calc::Problem &p : calc::findProblems(h, library, package))
        n += p.kind == calc::Problem::Kind::PanelCrossing;
    return n;
}

} // namespace

class TestVehicle : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(u"tbh-tests"_s);
        QCoreApplication::setApplicationName(u"tst_vehicle"_s);
        QSettings().clear();
    }

    void rendererDepthCutAndSeeThrough()
    {
        const QSize size(200, 200);
        SoftRenderer r;
        // A red square at z = 0 and a green one in front of it (z = 1), drawn far first and
        // near first: the near one wins either way.
        for (bool nearFirst : {false, true}) {
            r.begin(size, topDown(size), QVector3D(0, 0, 10), Qt::white);
            auto red = [&] { r.polygon({{-2, -2, 0}, {2, -2, 0}, {2, 2, 0}, {-2, 2, 0}}, QColor(200, 0, 0)); };
            auto green = [&] { r.polygon({{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, QColor(0, 200, 0)); };
            if (nearFirst) {
                green();
                red();
            } else {
                red();
                green();
            }
            const QImage img = r.finish();
            QCOMPARE(img.pixelColor(100, 100), QColor(0, 200, 0)); // facing the head light: full color
            QVERIFY(img.pixelColor(100 + 25, 100 + 25).red() > 180); // the red ring around it (2 units = 35 px)
            QCOMPARE(img.pixelColor(2, 2), QColor(Qt::white));
        }
        // A cut keeping x <= 0 removes the right half.
        r.begin(size, topDown(size), QVector3D(0, 0, 10), Qt::white);
        r.setSection(QVector4D(1, 0, 0, 0));
        r.polygon({{-2, -2, 0}, {2, -2, 0}, {2, 2, 0}, {-2, 2, 0}}, QColor(200, 0, 0));
        r.line({-2, 1.5f, 0}, {2, 1.5f, 0}, Qt::blue, 3);
        QImage cut = r.finish();
        QVERIFY(cut.pixelColor(80, 100).red() > 180); // head light: a little less off center
        QCOMPARE(cut.pixelColor(120, 100), QColor(Qt::white));
        QVERIFY(r.kept({-1, 0, 0}) && !r.kept({1, 0, 0}));
        QVERIFY(countColor(cut, Qt::blue, 10) > 0);                // the line's kept half, over the square
        QCOMPARE(cut.pixelColor(115, 74), QColor(Qt::white)); // the line stops at the cut (y 1.5 = 26 px up)
        QCOMPARE(cut.pixelColor(85, 74), QColor(Qt::blue));
        // See-through: blends with what is behind and hides nothing.
        r.begin(size, topDown(size), QVector3D(0, 0, 10), Qt::white);
        r.polygon({{-2, -2, 0}, {2, -2, 0}, {2, 2, 0}, {-2, 2, 0}}, QColor(200, 0, 0));
        QColor glass(0, 0, 200);
        glass.setAlphaF(0.5);
        r.polygon({{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, glass);
        const QImage mixed = r.finish();
        const QColor m = mixed.pixelColor(100, 100);
        QVERIFY(m.red() > 80 && m.red() < 120 && m.blue() > 80 && m.blue() < 120);
        // Behind the camera: nothing drawn, no crash.
        r.begin(size, topDown(size), QVector3D(0, 0, 10), Qt::white);
        r.polygon({{-2, -2, 20}, {2, -2, 20}, {2, 2, 20}}, Qt::red);
        QCOMPARE(countNot(r.finish(), Qt::white), 0);
    }

    void vehicleTabShowsTheChosenPackage()
    {
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(900, 600);
        editor.show();
        auto *tabs = editor.findChild<QTabBar *>(u"layoutViewTabs"_s);
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(0), u"Form board"_s);
        QCOMPARE(tabs->tabText(1), u"Vehicle"_s);
        QVERIFY(!editor.isVehicleShown());
        editor.showVehicle(true);
        QVERIFY(editor.vehicleView()->isVisible());

        VehicleView *view = editor.vehicleView();
        QVERIFY(!view->package());
        const QColor base = view->palette().color(QPalette::Base);
        QCOMPARE(countNot(view->render(QSize(300, 200)), base), 0); // nothing chosen, nothing drawn

        // Choosing the demo body is an undoable harness change; the banner says it is made up.
        HarnessInfo info = doc.model()->harness().info;
        info.vehiclePackage = u"demo-body"_s;
        doc.model()->setInfo(info);
        QVERIFY(view->package());
        QVERIFY(view->package()->demo);
        auto *banner = view->findChild<QLabel *>(u"vehicleBanner"_s);
        QVERIFY2(banner->text().contains(u"not a real vehicle"_s), qPrintable(banner->text()));

        view->setPreset(VehicleView::Preset::Iso);
        const QSize size(400, 300);
        const int all = countNot(view->render(size), base);
        QVERIFY(all > 4000);
        // Turning layers off and cutting away draw less.
        view->setLayers(VehicleView::AllLayers & ~VehicleView::Body);
        const int noBody = countNot(view->render(size), base);
        QVERIFY2(noBody < all, qPrintable(u"%1 %2"_s.arg(noBody).arg(all)));
        view->setLayers(VehicleView::AllLayers);
        view->setSection(VehicleView::Section::Across, 0.3);
        const int cut = countNot(view->render(size), base);
        QVERIFY2(cut < all, qPrintable(u"%1 %2"_s.arg(cut).arg(all)));
        view->setSection(VehicleView::Section::None, 0.5);
        // Views from the front and the top differ.
        view->setPreset(VehicleView::Preset::Front);
        const QImage front = view->render(size);
        view->setPreset(VehicleView::Preset::Top);
        QVERIFY(front != view->render(size));

        // A package that is not installed is named in the banner.
        info.vehiclePackage = u"no-such-car"_s;
        doc.model()->setInfo(info);
        QVERIFY(!view->package());
        QVERIFY(banner->text().contains(u"not installed"_s));
    }

    void placeRouteAndMeasureInTheVehicle()
    {
        // The demo body (made-up geometry): front compartment floor z = 450 (x 150-1000),
        // firewall x = 1000, dash top z = 950 (x 1000-1350), a fuse panel box behind the
        // firewall (x 1120-1180, y -550 to -350, z 630-770).
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(1000, 700);
        editor.show();
        editor.showVehicle(true);
        VehicleView *view = editor.vehicleView();
        QSignalSpy status(view, &VehicleView::statusMessage);
        QSignalSpy packages(view, &VehicleView::packageChanged);

        Harness h;
        for (const QString &id : {u"ecu"_s, u"sensor"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            h.connectors.push_back(c);
        }
        h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"ecu"_s, QPointF(0, 0), {}, {}},
                         LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"sensor"_s, QPointF(500, 0), {}, {}}};
        LayoutSegment seg;
        seg.id = u"s1"_s;
        seg.nodeA = u"n1"_s;
        seg.nodeB = u"n2"_s;
        seg.label = u"Main"_s;
        h.layoutSegments = {seg};
        h.info.vehiclePackage = u"demo-body"_s;
        doc.model()->reset(h);
        QVERIFY(view->package());
        QVERIFY(!packages.isEmpty() && packages.last().at(0).value<const vehicle::Package *>() == view->package());
        view->setPreset(VehicleView::Preset::Top);
        view->fit();
        const Library &library = doc.model()->library();

        // Placing needs something selected to place.
        view->setTool(VehicleView::Tool::Place);
        QVERIFY(!view->clickAt(*view->toCanvas({700, -200, 450})));
        QVERIFY(status.last().at(0).toString().startsWith(u"Select one connector"_s));
        // ECU on the front compartment floor, by a real click: it stands 10 mm off the floor,
        // toward the camera (above). One undo step.
        Selection s;
        s.connectors = {u"ecu"_s};
        selection.setSelection(s);
        const int top = view->findChild<QLabel *>(u"vehicleBanner"_s)->geometry().bottom() + 1;
        QTest::mouseClick(view, Qt::LeftButton, {}, (*view->toCanvas({700, -200, 450}) + QPointF(0, top)).toPoint());
        const LayoutNode *n1 = doc.model()->find<LayoutNode>(u"n1"_s);
        QVERIFY(n1->vehiclePos);
        QVERIFY2(near(*n1->vehiclePos, {700, -200, 450 + VehicleView::kStandoffMm}, 3),
                 qPrintable(u"%1 %2 %3"_s.arg(n1->vehiclePos->x).arg(n1->vehiclePos->y).arg(n1->vehiclePos->z)));
        QVERIFY2(status.last().at(0).toString().startsWith(u"Placed ECU at"_s), qPrintable(status.last().at(0).toString()));
        QCOMPARE(doc.undoStack()->count(), 1);
        // SENSOR on top of the fuse panel, behind the firewall. The dash top is over it: cut
        // the body away above 810 mm to reach it (what is cut away is not picked).
        s.connectors = {u"sensor"_s};
        selection.setSelection(s);
        const auto [lo, hi] = view->package()->bounds();
        view->setSection(VehicleView::Section::Height, (810 - lo.z) / (hi.z - lo.z));
        QVERIFY(view->clickAt(*view->toCanvas({1150, -450, 770})));
        const LayoutNode *n2 = doc.model()->find<LayoutNode>(u"n2"_s);
        QVERIFY2(n2->vehiclePos && near(*n2->vehiclePos, {1150, -450, 780}, 3),
                 qPrintable(u"%1 %2 %3"_s.arg(n2->vehiclePos->x).arg(n2->vehiclePos->y).arg(n2->vehiclePos->z)));
        // The straight run from the ECU goes through the firewall.
        QCOMPARE(crossingProblems(doc.model()->harness(), library, view->package()), 1);
        QCOMPARE(crossingProblems(doc.model()->harness(), library, nullptr), 0); // no vehicle: no check
        // Clicking off the body places nothing.
        QVERIFY(!view->clickAt(QPointF(2, 2)));

        // Route the segment through a point on the front compartment floor.
        s = {};
        s.layoutSegments = {u"s1"_s};
        selection.setSelection(s);
        view->setTool(VehicleView::Tool::Route);
        QVERIFY(view->clickAt(*view->toCanvas({700, -450, 450})));
        const LayoutSegment *s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        QCOMPARE(s1->vehiclePath.size(), size_t(1));
        QVERIFY2(near(s1->vehiclePath[0], {700, -450, 460}, 3), qPrintable(u"%1 %2 %3"_s.arg(s1->vehiclePath[0].x).arg(s1->vehiclePath[0].y).arg(s1->vehiclePath[0].z)));
        QCOMPARE(crossingProblems(doc.model()->harness(), library, view->package()), 1);
        QVERIFY(status.last().at(0).toString().contains(u"long in the vehicle"_s));

        // Lengths from the route.
        view->lengthsFromRoutes();
        s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        n1 = doc.model()->find<LayoutNode>(u"n1"_s);
        n2 = doc.model()->find<LayoutNode>(u"n2"_s);
        const double routed = distance(*n1->vehiclePos, s1->vehiclePath[0]) + distance(s1->vehiclePath[0], *n2->vehiclePos);
        QCOMPARE(s1->lengthMm, std::round(routed));
        QVERIFY(status.last().at(0).toString().startsWith(u"Set the length of 1 segment"_s));
        view->lengthsFromRoutes();
        QVERIFY(status.last().at(0).toString().contains(u"already match"_s));

        // A grommet in the firewall clears the problem.
        view->markGrommets();
        QCOMPARE(doc.model()->find<LayoutSegment>(u"s1"_s)->grommetPanels, QStringList{u"firewall"_s});
        QVERIFY(status.last().at(0).toString().contains(u"Firewall"_s));
        QCOMPARE(crossingProblems(doc.model()->harness(), library, view->package()), 0);

        // The new harness is drawn in green, and only with its layer on.
        const QSize size = QSize(600, 400);
        const int green = countColor(view->render(size), QColor(46, 158, 72), 30)
                          + countColor(view->render(size), QColor(20, 100, 40), 30);
        view->setLayers(VehicleView::AllLayers & ~VehicleView::NewHarness & ~VehicleView::Points);
        const int none = countColor(view->render(size), QColor(46, 158, 72), 30)
                         + countColor(view->render(size), QColor(20, 100, 40), 30);
        QVERIFY2(green > none + 20, qPrintable(u"%1 %2"_s.arg(green).arg(none)));
        view->setLayers(VehicleView::AllLayers & ~VehicleView::Points);

        // Selecting by clicking: a placed point, then a routed run, then nothing.
        view->setTool(VehicleView::Tool::Select);
        QVERIFY(view->clickAt(*view->toCanvas(*n2->vehiclePos)));
        QCOMPARE(selection.selection().layoutNodes, QSet<QString>{u"n2"_s});
        const vehicle::Vec3 mid{n1->vehiclePos->x, (n1->vehiclePos->y - 450) / 2, n1->vehiclePos->z};
        QVERIFY(view->clickAt(*view->toCanvas(mid)));
        QCOMPARE(selection.selection().layoutSegments, QSet<QString>{u"s1"_s});
        QVERIFY(!view->clickAt(QPointF(2, 2)));
        QVERIFY(selection.selection().isEmpty());

        // Clear: the selected segment's route and grommets, then a point; each undoable.
        selection.setSelection(s);
        view->clearSelected();
        QVERIFY(doc.model()->find<LayoutSegment>(u"s1"_s)->vehiclePath.empty());
        QVERIFY(doc.model()->find<LayoutSegment>(u"s1"_s)->grommetPanels.isEmpty());
        doc.undoStack()->undo();
        QCOMPARE(doc.model()->find<LayoutSegment>(u"s1"_s)->vehiclePath.size(), size_t(1));
        s = {};
        s.layoutNodes = {u"n1"_s};
        selection.setSelection(s);
        view->clearSelected();
        QVERIFY(!doc.model()->find<LayoutNode>(u"n1"_s)->vehiclePos);
        QVERIFY(status.last().at(0).toString().startsWith(u"Took ECU out"_s));

        // Escape goes back to selecting.
        view->setTool(VehicleView::Tool::Route);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(view->tool(), VehicleView::Tool::Select);

        // Insert Bulkhead on the routed segment: with the vehicle, the panel and position
        // default to where the route goes through the firewall.
        doc.undoStack()->undo(); // the ECU back in place
        const std::vector<calc::PanelCrossing> crossings =
            calc::segmentCrossings(doc.model()->harness(), *doc.model()->find<LayoutSegment>(u"s1"_s), *view->package());
        QCOMPARE(crossings.size(), size_t(1));
        BulkheadDialog withVehicle(doc.model(), u"s1"_s, view->package());
        const BulkheadPlacement placed = withVehicle.placement();
        QCOMPARE(placed.panel, u"Firewall"_s);
        QVERIFY(placed.vehicleAlongMm);
        QCOMPARE(*placed.vehicleAlongMm, crossings[0].alongMm);
        BulkheadDialog without(doc.model(), u"s1"_s);
        QVERIFY(without.placement().panel.isEmpty());
        QVERIFY(!without.placement().vehicleAlongMm);
    }
};

QTEST_MAIN(TestVehicle)
#include "tst_vehicle.moc"
