// SPDX-License-Identifier: GPL-3.0-or-later
#include "Document.h"
#include "commands/EditOps.h"
#include "calc/Bulkhead.h"
#include "model/ModuleSheets.h"
#include "LibraryStore.h"
#include "io/TbhFile.h"
#include "calc/VehicleFit.h"
#include "calc/VehicleRoute.h"
#include "calc/WireLength.h"
#include "layout/LayoutView.h"
#include "LibraryStore.h"
#include "ui/BulkheadDialog.h"
#include "ui/ComponentDialog.h"
#include "SelectionModel.h"
#include "vehicle/SoftRenderer.h"
#include "vehicle/VehicleLibrary.h"
#include "vehicle/VehicleView.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QListWidget>
#include <QMenu>
#include <QSignalSpy>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTest>
#include <QToolButton>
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

    void builtInPackagesLoad()
    {
        // The shipped packages read cleanly; the Corvair body starts from the Fisher underbody points.
        QStringList warnings;
        const auto entries = vehicleLibrary::load(&warnings);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join(u'\n')));
        auto corvair = std::find_if(entries.begin(), entries.end(), [](const vehicleLibrary::Entry &e) {
            return e.package.id == u"chevrolet-corvair-1965-69-convertible"_s;
        });
        QVERIFY(corvair != entries.end());
        QVERIFY(corvair->builtIn && !corvair->package.demo);
        QCOMPARE(corvair->package.yearFrom, 1965);
        QVERIFY(corvair->package.points.size() >= 16);
        const vehicle::RefPoint *fs = corvair->package.point(u"fs-R"_s);
        QVERIFY(fs);
        QVERIFY(fs->mm.y > 0); // passenger side is +y
        // The rough-in body: panels and parts to place on, all still [VERIFY] until surveyed.
        QVERIFY(corvair->package.panels.size() >= 15);
        QVERIFY(!corvair->package.parts.empty());
        QCOMPARE(corvair->package.statusCounts().second, 0);
        QVERIFY(corvair->package.source(u"rough-in"_s));
        // The exterior skin: the body and the raised top, shape only, also [VERIFY].
        QCOMPARE(corvair->package.skins.size(), size_t(2));
        for (const vehicle::Skin &skin : corvair->package.skins) {
            QCOMPARE(skin.status, vehicle::Status::Verify);
            QCOMPARE(skin.source, u"rough-in"_s);
            QVERIFY(skin.triangles.size() > 1000);
        }
    }

    void exteriorSkinIsALayer()
    {
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(900, 600);
        editor.show();
        editor.showVehicle(true);
        VehicleView *view = editor.vehicleView();
        HarnessInfo info = doc.model()->harness().info;
        info.vehiclePackage = u"chevrolet-corvair-1965-69-convertible"_s;
        doc.model()->setInfo(info);
        QVERIFY(view->package());
        // In the Show menu, on at first.
        QToolButton *show = nullptr;
        for (QToolButton *b : view->findChildren<QToolButton *>()) {
            if (b->accessibleName() == u"Layers to show"_s)
                show = b;
        }
        QVERIFY(show && show->menu());
        QAction *skinAction = nullptr;
        for (QAction *a : show->menu()->actions()) {
            if (a->text() == u"Exterior skin"_s)
                skinAction = a;
        }
        QVERIFY(skinAction && skinAction->isChecked());
        // Drawn: the car is bigger with it, and solid it hides what is inside.
        const QColor base = view->palette().color(QPalette::Base);
        const QSize size(400, 300);
        view->setPreset(VehicleView::Preset::Side);
        view->setLayers(VehicleView::Skin);
        const int skinOnly = countNot(view->render(size), base);
        view->setLayers(VehicleView::Body);
        const int panelsOnly = countNot(view->render(size), base);
        QVERIFY2(skinOnly > panelsOnly, qPrintable(u"%1 %2"_s.arg(skinOnly).arg(panelsOnly)));
        auto bluish = [](const QImage &image) { // the parts' color, at any shade
            int n = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const QColor c = image.pixelColor(x, y);
                    n += c.blue() > c.red() + 40;
                }
            }
            return n;
        };
        view->setLayers(VehicleView::AllLayers & ~VehicleView::Points);
        view->setSeeThrough(false);
        view->setPreset(VehicleView::Preset::Top); // from the side the wheel housings show through the openings
        const int partsBehindSkin = bluish(view->render(size));
        skinAction->setChecked(false);
        QVERIFY(!(view->layers() & VehicleView::Skin));
        const int partsBare = bluish(view->render(size));
        QVERIFY2(partsBehindSkin * 20 < partsBare, qPrintable(u"%1 %2"_s.arg(partsBehindSkin).arg(partsBare)));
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

    void routesAlongPanelsThroughMountsAndTakesTheLength()
    {
        // Two connectors placed in the demo cabin: on the firewall's cabin face, high up, and on
        // the floor further back. Along panels lays the loom down the firewall and over the
        // floor; its length then counts for the segment, unless a measured one is locked.
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(1000, 700);
        editor.show();
        editor.showVehicle(true);
        VehicleView *view = editor.vehicleView();
        QSignalSpy status(view, &VehicleView::statusMessage);
        Harness h;
        for (const QString &id : {u"a"_s, u"b"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            h.connectors.push_back(c);
        }
        h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"a"_s, QPointF(0, 0), {}, {}, vehicle::Vec3{1030, -500, 800}},
                         LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"b"_s, QPointF(500, 0), {}, {}, vehicle::Vec3{2500, 300, 270}}};
        LayoutSegment seg;
        seg.id = u"s1"_s;
        seg.nodeA = u"n1"_s;
        seg.nodeB = u"n2"_s;
        seg.label = u"Main"_s;
        seg.lengthMm = 999; // a drawing estimate
        h.layoutSegments = {seg};
        h.info.vehiclePackage = u"demo-body"_s;
        doc.model()->reset(h);
        QVERIFY(view->package());
        const auto counted = [&] {
            const LayoutSegment *s = doc.model()->find<LayoutSegment>(u"s1"_s);
            return calc::segmentLengthMm(doc.model()->harness(), *s);
        };
        // Placed ends: the straight route already counts, over the estimate.
        QCOMPARE(calc::segmentLengthSource(doc.model()->harness(), *doc.model()->find<LayoutSegment>(u"s1"_s)),
                 calc::LengthSource::Route);
        const double straight = counted();
        view->routeAlongPanels();
        QVERIFY2(status.last().at(0).toString().startsWith(u"Routed 1 segment"_s), qPrintable(status.last().at(0).toString()));
        const LayoutSegment *s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        QVERIFY(!s1->vehiclePath.empty());
        QCOMPARE(crossingProblems(doc.model()->harness(), doc.model()->library(), view->package()), 0);
        const double along = counted();
        QVERIFY(along > straight && along < 2400);
        QCOMPARE(doc.undoStack()->count(), 1);

        // Supports: no limit set, no check; at 18 in the long floor run needs mounts.
        auto spacingProblems = [&] {
            int n = 0;
            for (const calc::Problem &p : calc::findProblems(doc.model()->harness(), doc.model()->library(), view->package()))
                n += p.kind == calc::Problem::Kind::SupportSpacing;
            return n;
        };
        QCOMPARE(spacingProblems(), 0);
        view->suggestMounts();
        QVERIFY(status.last().at(0).toString().contains(u"maximum spacing"_s));
        Settings settings = doc.model()->harness().settings;
        settings.maxSupportSpacingMm = 457.2;
        doc.model()->setSettings(settings);
        QCOMPARE(spacingProblems(), 1);
        view->suggestMounts();
        int mounts = 0;
        for (const LayoutAccessory &a : doc.model()->harness().accessories) {
            if (a.kind == AccessoryKind::Mount) {
                ++mounts;
                QVERIFY(a.vehiclePos && !a.panelId.isEmpty() && a.segmentId == u"s1"_s);
                QVERIFY(a.offsetMm > 0 && a.offsetMm < along);
            }
        }
        QVERIFY2(mounts >= 4, qPrintable(QString::number(mounts)));
        QCOMPARE(spacingProblems(), 0);
        // Re-routing goes through the mounts and keeps them supporting the run.
        view->routeAlongPanels();
        QCOMPARE(spacingProblems(), 0);

        // A measured length locks: it beats the route.
        LayoutSegment locked = *doc.model()->find<LayoutSegment>(u"s1"_s);
        locked.lengthMm = 2000;
        locked.lengthLocked = true;
        doc.model()->update(locked);
        QCOMPARE(counted(), 2000.0);
        QCOMPARE(calc::segmentLengthSource(doc.model()->harness(), locked), calc::LengthSource::Measured);
    }

    void dragsRouteHandlesAndTheRouteSettles()
    {
        // The demo cabin: a loom from the firewall's cabin face down to the floor, routed along
        // the panels. Dragging one of its route points pins the route there; dragging the pin
        // moves it; moving an end resettles the route; removing the pin lets it go.
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(1000, 700);
        editor.show();
        editor.showVehicle(true);
        VehicleView *view = editor.vehicleView();
        Harness h;
        for (const QString &id : {u"a"_s, u"b"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            h.connectors.push_back(c);
        }
        h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"a"_s, QPointF(0, 0), {}, {}, vehicle::Vec3{1030, -500, 800}},
                         LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"b"_s, QPointF(500, 0), {}, {}, vehicle::Vec3{2500, 300, 270}}};
        LayoutSegment seg;
        seg.id = u"s1"_s;
        seg.nodeA = u"n1"_s;
        seg.nodeB = u"n2"_s;
        h.layoutSegments = {seg};
        h.info.vehiclePackage = u"demo-body"_s;
        doc.model()->reset(h);
        view->setPreset(VehicleView::Preset::Top);
        view->fit();
        view->routeAlongPanels();
        const LayoutSegment *s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        QVERIFY(s1->routeAuto && s1->vehiclePath.size() >= 2);
        const int steps = doc.undoStack()->count();
        auto pins = [&] {
            std::vector<LayoutAccessory> out;
            for (const LayoutAccessory &a : doc.model()->harness().accessories)
                if (a.kind == AccessoryKind::Pin)
                    out.push_back(a);
            return out;
        };
        auto throughPin = [&] {
            const LayoutSegment *s = doc.model()->find<LayoutSegment>(u"s1"_s);
            const vehicle::Vec3 at = *pins().front().vehiclePos;
            return std::any_of(s->vehiclePath.begin(), s->vehiclePath.end(), [&](const vehicle::Vec3 &q) { return near(q, at, 0.01); });
        };
        // A router point dragged onto the floor near the LH rocker becomes a pin there.
        const vehicle::Vec3 point = s1->vehiclePath[1];
        QVERIFY(view->dragRouteHandle(*view->toCanvas(point), *view->toCanvas({2000, -700, 250})));
        QCOMPARE(pins().size(), size_t(1));
        QVERIFY2(near(*pins().front().vehiclePos, {2000, -700, 250 + 6}, 30),
                 qPrintable(u"%1 %2 %3"_s.arg(pins().front().vehiclePos->x).arg(pins().front().vehiclePos->y).arg(pins().front().vehiclePos->z)));
        QVERIFY(throughPin());
        QCOMPARE(crossingProblems(doc.model()->harness(), doc.model()->library(), view->package()), 0);
        QCOMPARE(doc.undoStack()->count(), steps + 1);
        // The pin itself drags (no second pin), and the route follows it.
        QVERIFY(view->dragRouteHandle(*view->toCanvas(*pins().front().vehiclePos), *view->toCanvas({2400, -700, 250})));
        QCOMPARE(pins().size(), size_t(1));
        QVERIFY(pins().front().vehiclePos->x > 2300);
        QVERIFY(throughPin());
        // Moving an end in the vehicle settles the route again, still through the pin: one step.
        const int before = doc.undoStack()->count();
        Selection select;
        select.connectors = {u"b"_s};
        selection.setSelection(select);
        view->setTool(VehicleView::Tool::Place);
        QVERIFY(view->clickAt(*view->toCanvas({3000, 500, 250})));
        QCOMPARE(doc.undoStack()->count(), before + 1);
        QVERIFY(throughPin());
        QCOMPARE(crossingProblems(doc.model()->harness(), doc.model()->library(), view->package()), 0);
        // Clearing the selected pin removes it, and the route lets go.
        select = {};
        select.accessories = {pins().front().id};
        selection.setSelection(select);
        view->clearSelected();
        QVERIFY(pins().empty());
        QVERIFY(doc.model()->find<LayoutSegment>(u"s1"_s)->routeAuto);
        doc.undoStack()->undo();
        QCOMPARE(pins().size(), size_t(1));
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

    void componentsListAndMenu()
    {
        // The demo body (made-up geometry), seen from above and cut away above 810 mm.
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(1200, 760);
        editor.show();
        editor.showVehicle(true);
        VehicleView *view = editor.vehicleView();
        QSignalSpy status(view, &VehicleView::statusMessage);
        auto lastStatus = [&] { return status.isEmpty() ? QString() : status.last().at(0).toString(); };

        Harness h;
        for (const auto &[id, label] : {std::pair{u"ecu"_s, u"ECU-MAIN"_s}, std::pair{u"ms3x"_s, u"MS3X"_s},
                                        std::pair{u"sensor"_s, u"SENSOR"_s}}) {
            Connector c;
            c.id = id;
            c.label = label;
            h.connectors.push_back(c);
        }
        h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"ecu"_s, QPointF(0, 0), {}, {}},
                         LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"ms3x"_s, QPointF(0, 50), {}, {}},
                         LayoutNode{u"n3"_s, LayoutNodeType::Connector, u"sensor"_s, QPointF(500, 0), {}, {}},
                         LayoutNode{u"b1"_s, LayoutNodeType::Branch, {}, QPointF(200, 0), {}, {}}};
        for (const auto &[id, a, b] : {std::tuple{u"s1"_s, u"n1"_s, u"b1"_s}, std::tuple{u"s2"_s, u"n2"_s, u"b1"_s},
                                       std::tuple{u"s3"_s, u"b1"_s, u"n3"_s}}) {
            LayoutSegment seg;
            seg.id = id;
            seg.nodeA = a;
            seg.nodeB = b;
            h.layoutSegments.push_back(seg);
        }
        Component ecu; // a made-up size for the test
        ecu.id = u"ecu-box"_s;
        ecu.name = u"ECU"_s;
        ecu.sizeMm = {200, 150, 40};
        for (const QString &id : {u"ecu"_s, u"ms3x"_s}) {
            ComponentPort p;
            p.id = id;
            p.name = id;
            p.connectorId = id;
            ecu.ports.push_back(p);
        }
        h.components = {ecu};
        h.info.vehiclePackage = u"demo-body"_s;
        doc.model()->reset(h);
        view->setPreset(VehicleView::Preset::Top);
        view->fit();
        const auto [lo, hi] = view->package()->bounds();
        view->setSection(VehicleView::Section::Height, (810 - lo.z) / (hi.z - lo.z));
        QCoreApplication::processEvents();

        // The list: the component, then the points not on it, branch points named by what
        // meets there. Connectors on the component are not listed on their own.
        auto *unplaced = view->findChild<QListWidget *>(u"vehicleUnplaced"_s);
        auto *title = view->findChild<QLabel *>(u"vehicleUnplacedTitle"_s);
        auto *components = view->findChild<QListWidget *>(u"vehicleComponents"_s);
        QVERIFY(unplaced && title && components);
        QStringList texts;
        for (int i = 0; i < unplaced->count(); ++i)
            texts << unplaced->item(i)->text();
        QCOMPARE(texts, (QStringList{u"ECU (component)"_s, u"SENSOR"_s, u"branch point (ECU-MAIN, MS3X, SENSOR)"_s}));
        QCOMPARE(title->text(), u"Not in the vehicle yet (3)."_s);
        QCOMPARE(components->count(), 1);
        QCOMPARE(components->item(0)->text(), u"ECU (not placed) [VERIFY]"_s);

        // Clicking the first selects the component; Place puts it on the front compartment
        // floor (z 450): its bottom on the floor, its connectors on its end, and the next
        // item in the list selected.
        QTest::mouseClick(unplaced->viewport(), Qt::LeftButton, {}, unplaced->visualItemRect(unplaced->item(0)).center());
        QCOMPARE(selection.selection().components, QSet<QString>{u"ecu-box"_s});
        view->setTool(VehicleView::Tool::Place);
        QVERIFY(view->clickAt(*view->toCanvas({600, -200, 450})));
        const Component *placed = &doc.model()->harness().components[0];
        QVERIFY(placed->vehiclePos && near(*placed->vehiclePos, {600, -200, 470}, 3));
        QVERIFY(near(placed->up, {0, 0, 1}, 1e-9));
        std::vector<vehicle::Vec3> at = calc::componentPortPoints(*placed);
        QVERIFY(near(*doc.model()->find<LayoutNode>(u"n1"_s)->vehiclePos, at[0], 0.1));
        QVERIFY(near(*doc.model()->find<LayoutNode>(u"n2"_s)->vehiclePos, at[1], 0.1));
        QVERIFY(near(at[0], {700, -237.5, 470}, 3));
        QVERIFY2(lastStatus().startsWith(u"Placed ECU on the Front compartment floor, with ECU-MAIN, MS3X on it."_s),
                 qPrintable(lastStatus()));
        QVERIFY(lastStatus().contains(u"[VERIFY]"_s));
        QCOMPARE(selection.selection().layoutNodes, QSet<QString>{u"n3"_s}); // SENSOR, next in the list
        QCOMPARE(doc.undoStack()->count(), 1); // the box and its connectors: one step
        QCoreApplication::processEvents();
        QCOMPARE(unplaced->count(), 2);

        // SENSOR on the fuse panel, then the branch point on the front floor: done.
        QVERIFY(view->clickAt(*view->toCanvas({1150, -450, 770})));
        QCOMPARE(selection.selection().layoutNodes, QSet<QString>{u"b1"_s});
        QCoreApplication::processEvents();
        QVERIFY(view->clickAt(*view->toCanvas({900, -200, 450})));
        QCoreApplication::processEvents();
        QCOMPARE(unplaced->count(), 0);
        QCOMPARE(title->text(), u"Everything is in the vehicle."_s);
        QCOMPARE(crossingProblems(doc.model()->harness(), doc.model()->library(), view->package()), 1); // s3

        // A connector on the component goes where the component goes.
        Selection s;
        s.connectors = {u"ecu"_s};
        selection.setSelection(s);
        QVERIFY(!view->clickAt(*view->toCanvas({300, 0, 450})));
        QVERIFY2(lastStatus().contains(u"is on the component ECU"_s), qPrintable(lastStatus()));

        // Turning the component moves its connectors with it.
        s = {};
        s.components = {u"ecu-box"_s};
        selection.setSelection(s);
        view->turnComponent();
        placed = &doc.model()->harness().components[0];
        QCOMPARE(placed->turnDeg, 90.0);
        at = calc::componentPortPoints(*placed);
        QVERIFY(near(*doc.model()->find<LayoutNode>(u"n1"_s)->vehiclePos, at[0], 0.1));
        QVERIFY(std::abs(at[0].y - (placed->vehiclePos->y + 100)) < 0.01); // its end now faces +y

        // The right-click menu at the red marker: bulkhead or grommet there.
        const std::vector<calc::PanelCrossing> crossings =
            calc::panelCrossings(doc.model()->harness(), *view->package());
        QCOMPARE(crossings.size(), size_t(1));
        QSignalSpy bulkhead(view, &VehicleView::insertBulkheadRequested);
        std::unique_ptr<QMenu> menu(view->contextMenuFor(*view->toCanvas(crossings[0].at)));
        QCOMPARE(selection.selection().layoutSegments, QSet<QString>{u"s3"_s});
        QStringList actions;
        for (QAction *a : menu->actions()) {
            if (!a->isSeparator())
                actions << a->text();
        }
        QCOMPARE(actions, (QStringList{u"Insert Bulkhead at the Firewall..."_s, u"Grommet at the Firewall"_s,
                                       u"Clear Route"_s, u"Add Component..."_s}));
        menu->actions()[0]->trigger();
        QCOMPARE(bulkhead.count(), 1);
        QCOMPARE(bulkhead.last().at(0).toString(), u"s3"_s);
        QCOMPARE(bulkhead.last().at(1).toString(), u"firewall"_s);
        menu->actions()[1]->trigger();
        QCOMPARE(doc.model()->find<LayoutSegment>(u"s3"_s)->grommetPanels, QStringList{u"firewall"_s});
        QCOMPARE(crossingProblems(doc.model()->harness(), doc.model()->library(), view->package()), 0);

        // On the component: its own menu.
        placed = &doc.model()->harness().components[0];
        menu.reset(view->contextMenuFor(*view->toCanvas(*placed->vehiclePos)));
        QCOMPARE(selection.selection().components, QSet<QString>{u"ecu-box"_s});
        QCOMPARE(menu->actions()[0]->text(), u"Edit Component..."_s);

        // Taking the component out takes its connectors out too; one undo step puts them back.
        const int steps = doc.undoStack()->count();
        view->clearSelected();
        QVERIFY(!doc.model()->harness().components[0].vehiclePos);
        QVERIFY(!doc.model()->find<LayoutNode>(u"n1"_s)->vehiclePos);
        QVERIFY(!doc.model()->find<LayoutNode>(u"n2"_s)->vehiclePos);
        QCOMPARE(doc.undoStack()->count(), steps + 1);
        QCoreApplication::processEvents();
        QCOMPARE(unplaced->item(0)->text(), u"ECU (component)"_s);
        doc.undoStack()->undo();
        QVERIFY(doc.model()->find<LayoutNode>(u"n1"_s)->vehiclePos);

        // Removing it leaves its connectors where they are.
        view->removeComponent();
        QVERIFY(doc.model()->harness().components.empty());
        QVERIFY(doc.model()->find<LayoutNode>(u"n1"_s)->vehiclePos);
        QVERIFY(selection.selection().components.isEmpty());
    }

    void componentDialogAndLibrary()
    {
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        Harness h;
        for (const auto &[id, label] : {std::pair{u"ecu"_s, u"ECU-MAIN"_s}, std::pair{u"ms3x"_s, u"MS3X"_s}}) {
            Connector c;
            c.id = id;
            c.label = label;
            h.connectors.push_back(c);
        }
        h.info.units = Units::Millimeters;
        doc.model()->reset(h);
        doc.model()->setUserLibrary(libraryStore::defaultLibrary());
        const ComponentPart *ms3 = doc.model()->library().componentPart(u"MS3 V3.57 + MS3X"_s);
        QVERIFY(ms3);

        // Starting from the library part fills in its size and ports.
        Component fresh;
        fresh.id = u"cmp"_s;
        ComponentDialog dialog(doc.model()->harness(), doc.model()->library(), fresh);
        dialog.applyPart(*ms3);
        QTableWidget *ports = dialog.portTable();
        QCOMPARE(ports->rowCount(), int(ms3->ports.size()));
        Component c = dialog.component();
        QCOMPARE(c.sizeMm.x, 161.0);
        QCOMPARE(*c.flangeLengthMm, 182.0);
        QVERIFY(!c.sizeConfirmed);
        QVERIFY(c.mountingNotes.contains(u"85"_s));
        // Across shows as right of center as you face the face: on the other end that is the
        // box's -y, so a spot round-trips unchanged and a typed one is stored mirrored.
        QCOMPARE(*c.ports[4].face, ComponentFace::OtherEnd); // USB
        QCOMPARE(*c.ports[4].acrossMm, *ms3->ports[4].acrossMm);
        QCOMPARE(ports->item(4, 3)->text().toDouble(), -*ms3->ports[4].acrossMm);
        ports->item(4, 3)->setText(u"20"_s);
        QCOMPARE(*dialog.component().ports[4].acrossMm, -20.0);
        ports->item(4, 3)->setText(QString::number(-*ms3->ports[4].acrossMm));

        // Put the two DB37s on the end at measured spots, either side of center, and plug
        // the harness connectors in.
        auto set = [&](int row, int faceIndex, const QString &across, const QString &up, const QString &connector) {
            static_cast<QComboBox *>(ports->cellWidget(row, 2))->setCurrentIndex(faceIndex);
            ports->item(row, 3)->setText(across);
            ports->item(row, 4)->setText(up);
            ports->item(row, 5)->setCheckState(Qt::Checked);
            auto *plugged = static_cast<QComboBox *>(ports->cellWidget(row, 6));
            plugged->setCurrentIndex(plugged->findData(connector));
        };
        set(0, 1, u"-25"_s, u"5"_s, u"ecu"_s);  // index 1: End
        set(1, 1, u"25"_s, u"5"_s, u"ms3x"_s);
        c = dialog.component();
        QCOMPARE(*c.ports[0].face, ComponentFace::End);
        QCOMPARE(*c.ports[0].acrossMm, -25.0);
        QVERIFY(c.ports[0].positionConfirmed);
        QCOMPARE(c.ports[0].connectorId, u"ecu"_s);
        QCOMPARE(c.ports[1].connectorId, u"ms3x"_s);
        QVERIFY(!c.ports[6].face); // the MAP port's place is still not known
        auto *ok = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(ok->isEnabled());
        // One connector in two ports is refused.
        auto *third = static_cast<QComboBox *>(ports->cellWidget(2, 6));
        third->setCurrentIndex(third->findData(u"ecu"_s));
        QVERIFY(!ok->isEnabled());
        third->setCurrentIndex(0);
        QVERIFY(ok->isEnabled());
        // A spot that is not a number is refused.
        ports->item(3, 3)->setText(u"abc"_s);
        QVERIFY(!ok->isEnabled());
        ports->item(3, 3)->setText(QString());

        // Saved to the library: the measured spots go with it, the harness connectors do not.
        QSignalSpy saved(&dialog, &ComponentDialog::saveToLibraryRequested);
        for (QPushButton *b : dialog.findChildren<QPushButton *>()) {
            if (b->text() == u"Save to &Library"_s)
                b->click();
        }
        QCOMPARE(saved.count(), 1);
        const ComponentPart part = saved.last().at(0).value<ComponentPart>();
        QCOMPARE(part.partNumber, u"MS3 V3.57 + MS3X"_s);
        QVERIFY(part.ports[0].positionConfirmed && part.ports[0].connectorId.isEmpty());
        editor.vehicleView()->saveComponentPart(part);
        const ComponentPart *kept = doc.model()->userLibrary().componentPart(u"MS3 V3.57 + MS3X"_s);
        QVERIFY(kept);
        QCOMPARE(*kept->ports[0].acrossMm, -25.0);
        QVERIFY(kept->description.contains(u"MS3X"_s)); // kept from the library entry
    }

    void grabsARunAnywhereAndPullsIt()
    {
        // The wire itself is a handle, not only its points: pressing anywhere along a run and
        // pulling bends a straight run, and pins a router run, where it is dropped.
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.resize(1000, 700);
        editor.show();
        editor.showVehicle(true);
        VehicleView *view = editor.vehicleView();
        Harness h;
        for (const QString &id : {u"a"_s, u"b"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            h.connectors.push_back(c);
        }
        h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"a"_s, QPointF(0, 0), {}, {}, vehicle::Vec3{1030, -500, 800}},
                         LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"b"_s, QPointF(500, 0), {}, {}, vehicle::Vec3{2500, 300, 270}}};
        LayoutSegment seg;
        seg.id = u"s1"_s;
        seg.nodeA = u"n1"_s;
        seg.nodeB = u"n2"_s;
        h.layoutSegments = {seg};
        h.info.vehiclePackage = u"demo-body"_s;
        doc.model()->reset(h);
        view->setPreset(VehicleView::Preset::Top);
        view->fit();
        auto mid = [](const vehicle::Vec3 &a, const vehicle::Vec3 &b) {
            return vehicle::Vec3{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
        };
        // A straight run (no route yet): grabbed halfway, it gets a route point where dropped.
        const vehicle::Vec3 halfway = mid({1030, -500, 800}, {2500, 300, 270});
        QVERIFY(view->dragRouteHandle(*view->toCanvas(halfway), *view->toCanvas({2000, -700, 250})));
        const LayoutSegment *s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        QCOMPARE(s1->vehiclePath.size(), size_t(1));
        QVERIFY(!s1->routeAuto);
        QVERIFY(near(s1->vehiclePath[0], {2000, -700, 250 + 6}, 30));
        // Grabbed again between that point and an end, it gets a second point in order.
        const vehicle::Vec3 firstPoint = s1->vehiclePath[0];
        QVERIFY(view->dragRouteHandle(*view->toCanvas(mid(firstPoint, {2500, 300, 270})), *view->toCanvas({2400, -200, 250})));
        s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        QCOMPARE(s1->vehiclePath.size(), size_t(2));
        QVERIFY(near(s1->vehiclePath[0], firstPoint, 0.01));
        doc.undoStack()->undo();
        doc.undoStack()->undo();
        QVERIFY(doc.model()->find<LayoutSegment>(u"s1"_s)->vehiclePath.empty());

        // A router run: grabbed on its longest stretch, away from its points, it is pinned there.
        view->routeAlongPanels();
        s1 = doc.model()->find<LayoutSegment>(u"s1"_s);
        QVERIFY(s1->routeAuto);
        const std::vector<vehicle::Vec3> run = *calc::segmentRoute3d(doc.model()->harness(), *s1);
        size_t longest = 0;
        for (size_t i = 0; i + 1 < run.size(); ++i) {
            if (calc::polylineLengthMm({run[i], run[i + 1]}) > calc::polylineLengthMm({run[longest], run[longest + 1]}))
                longest = i;
        }
        QVERIFY(view->dragRouteHandle(*view->toCanvas(mid(run[longest], run[longest + 1])), *view->toCanvas({2000, -700, 250})));
        int pins = 0;
        for (const LayoutAccessory &a : doc.model()->harness().accessories)
            pins += a.kind == AccessoryKind::Pin ? 1 : 0;
        QCOMPARE(pins, 1);
        QVERIFY(doc.model()->find<LayoutSegment>(u"s1"_s)->routeAuto);
        QCOMPARE(crossingProblems(doc.model()->harness(), doc.model()->library(), view->package()), 0);
        // Far from any run, nothing is grabbed (the view turns instead).
        QVERIFY(!view->dragRouteHandle(QPointF(5, 5), QPointF(40, 40)));
    }

    void estimatesAreFlaggedUntilPlacedOrConfirmed()
    {
        // A component and a point at first-estimate spots (seeded by the bridge): both are
        // problems until set by hand or confirmed, and the flags survive a save.
        Document doc;
        SelectionModel selection(doc.model());
        LayoutEditor editor(&doc, &selection);
        editor.showVehicle(true);
        Harness h;
        h.info.vehiclePackage = u"demo-body"_s;
        Connector c;
        c.id = u"c"_s;
        c.label = u"C"_s;
        c.pins = {Pin{u"c1"_s, u"1"_s}};
        h.connectors.push_back(c);
        LayoutNode n{u"n1"_s, LayoutNodeType::Connector, u"c"_s, QPointF(0, 0), {}, {}, vehicle::Vec3{1030, -500, 800}};
        n.vehicleEstimated = true;
        LayoutNode branch{u"n2"_s, LayoutNodeType::Branch, {}, QPointF(100, 0), {}, {}, vehicle::Vec3{1500, 0, 300}};
        branch.vehicleEstimated = true;
        h.layoutNodes = {n, branch};
        Component box;
        box.id = u"box"_s;
        box.name = u"Box"_s;
        box.sizeMm = {100, 80, 40};
        box.vehiclePos = vehicle::Vec3{2000, 300, 220};
        box.vehicleEstimated = true;
        h.components = {box};
        doc.model()->reset(h);
        auto estimates = [&] {
            QStringList ids;
            for (const calc::Problem &p : calc::findProblems(doc.model()->harness(), doc.model()->library()))
                if (p.kind == calc::Problem::Kind::VehicleEstimate)
                    ids << p.itemId;
            ids.sort();
            return ids;
        };
        QCOMPARE(estimates(), (QStringList{u"box"_s, u"n1"_s, u"n2"_s}));

        const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(u"estimates.tbh"_s);
        QString error;
        QVERIFY2(io::writeTbhFile(path, doc.model()->harness(), &error), qPrintable(error));
        auto read = io::readTbhFile(path, &error);
        QVERIFY2(read, qPrintable(error));
        QVERIFY(read->layoutNodes[0].vehicleEstimated && read->components[0].vehicleEstimated);
        QFile::remove(path);

        // Turning the component sets it by hand.
        Selection chosen;
        chosen.components.insert(u"box"_s);
        selection.setSelection(chosen);
        editor.vehicleView()->turnComponent();
        QCOMPARE(estimates(), (QStringList{u"n1"_s, u"n2"_s}));
        // Confirming one point leaves the other; confirming all clears it.
        auto command = confirmLayoutPoints(doc.model(), {u"n1"_s});
        QVERIFY(command);
        doc.undoStack()->push(command.release());
        QCOMPARE(estimates(), QStringList{u"n2"_s});
        command = confirmLayoutPoints(doc.model());
        doc.undoStack()->push(command.release());
        QVERIFY(estimates().isEmpty());
        QVERIFY(!confirmLayoutPoints(doc.model()));
        doc.undoStack()->undo();
        QCOMPARE(estimates(), QStringList{u"n2"_s});
    }

    void routesAGeneratedFile()
    {
        // TBH_ROUTE_CHECK_FILE=path/to/file.tbh: routes every placed segment of the file along
        // its vehicle package's panels and lists what is left (e.g. the Corvair example after
        // examples/corvair/build.sh).
        const QString file = qEnvironmentVariable("TBH_ROUTE_CHECK_FILE");
        if (file.isEmpty())
            QSKIP("TBH_ROUTE_CHECK_FILE not set");
        QString error;
        auto h = io::readTbhFile(file, &error);
        QVERIFY2(h, qPrintable(error));
        const vehicle::Package *package = nullptr;
        const std::vector<vehicleLibrary::Entry> entries = vehicleLibrary::load(nullptr);
        for (const vehicleLibrary::Entry &e : entries)
            if (e.package.id == h->info.vehiclePackage)
                package = &e.package;
        QVERIFY2(package, qPrintable(h->info.vehiclePackage));
        // Connectors in component ports sit on the ports as the app works them out (the bridge
        // computes them too).
        for (const Component &c : h->components) {
            if (!c.vehiclePos)
                continue;
            const std::vector<vehicle::Vec3> at = calc::componentPortPoints(c);
            for (size_t i = 0; i < c.ports.size(); ++i) {
                for (const LayoutNode &n : h->layoutNodes) {
                    if (c.ports[i].connectorId.isEmpty() || n.refId != c.ports[i].connectorId || !n.vehiclePos)
                        continue;
                    const double off = std::hypot(n.vehiclePos->x - at[i].x, n.vehiclePos->y - at[i].y,
                                                  n.vehiclePos->z - at[i].z);
                    QVERIFY2(off < 0.1, qPrintable(u"%1 port %2: %3 mm off"_s.arg(c.name, c.ports[i].id).arg(off)));
                }
            }
        }
        Document doc;
        doc.model()->reset(*h);
        QString libraryWarning;
        doc.model()->setUserLibrary(libraryStore::loadUserLibrary(&libraryWarning)); // as the app does
        // A bulkhead on each segment through a panel (grommet panels): what it would take.
        for (const LayoutSegment &s : h->layoutSegments) {
            if (s.grommetPanels.isEmpty())
                continue;
            std::vector<QString> ids;
            for (const calc::CrossingWire &c : calc::wiresThroughSegment(*h, s.id))
                ids.push_back(c.wireId);
            const calc::BulkheadPlan plan = calc::planBulkhead(*h, doc.model()->library(), ids, {});
            qInfo("bulkhead on %s: %d wires, %d housings%s", qPrintable(s.label), int(ids.size()),
                  int(plan.housings.size()), plan.usable() ? "" : " - cannot insert");
            for (const calc::BulkheadHousing &b : plan.housings)
                qInfo("  %s / %s: %d wires", qPrintable(b.receptacle.partNumber), qPrintable(b.plug.partNumber),
                      int(b.cavities.size()));
            for (const QString &p : plan.problems)
                qInfo("  cannot: %s", qPrintable(p));
            for (const QString &n : plan.notes)
                qInfo("  note: %s", qPrintable(n));
            if (plan.usable()) {
                // Inserted (on a copy): the modules it makes.
                Document trial;
                trial.model()->reset(*h);
                trial.model()->setUserLibrary(doc.model()->userLibrary());
                BulkheadPlacement place;
                place.segmentId = s.id;
                place.panel = s.grommetPanels.front();
                auto command = insertBulkhead(trial.model(), plan, place);
                QVERIFY(command);
                trial.undoStack()->push(command.release());
                Harness after = trial.model()->harness();
                syncModulesAndSheets(after);
                QStringList modules;
                for (const Module &m : after.modules)
                    modules << m.name;
                qInfo("  modules: %s", qPrintable(modules.join(u", "_s)));
            }
        }
        AutoRouteReport report;
        auto command = autoRouteSegments(doc.model(), *package, {}, &report);
        if (command)
            doc.undoStack()->push(command.release());
        qInfo("routed %d, unplaced %d", report.routed, report.unplaced);
        for (const QString &p : report.problems)
            qInfo("route problem: %s", qPrintable(p));
        if (const auto spacing = doc.model()->harness().settings.maxSupportSpacingMm) {
            MountReport mounts;
            if (auto added = suggestMounts(doc.model(), *package, {}, *spacing, &mounts))
                doc.undoStack()->push(added.release());
            qInfo("mounts added %d", mounts.added);
            for (const QString &u : mounts.unsupported)
                qInfo("nothing to mount to: %s", qPrintable(u));
        }
        std::map<int, int> kinds;
        for (const calc::Problem &p : calc::findProblems(doc.model()->harness(), doc.model()->library(), package)) {
            ++kinds[int(p.kind)];
            if (p.kind == calc::Problem::Kind::PanelCrossing || p.kind == calc::Problem::Kind::ComponentClash
                || p.kind == calc::Problem::Kind::ComponentConnector || p.kind == calc::Problem::Kind::SupportSpacing)
                qInfo("problem: %s", qPrintable(p.message));
        }
        for (const auto &[kind, count] : kinds)
            qInfo("problem kind %d: %d", kind, count);
        for (const LayoutSegment &s : doc.model()->harness().layoutSegments)
            if (!s.label.isEmpty())
                qInfo("%s: %.0f mm (%s)", qPrintable(s.label), calc::segmentLengthMm(doc.model()->harness(), s),
                      s.routeAuto ? "routed" : "not routed");
        // TBH_SCREENSHOT_DIR: the routed file in the Vehicle view, from the top and the side.
        if (const QString dir = qEnvironmentVariable("TBH_SCREENSHOT_DIR"); !dir.isEmpty()) {
            SelectionModel selection(doc.model());
            LayoutEditor editor(&doc, &selection);
            editor.resize(1600, 900);
            editor.show();
            editor.showVehicle(true);
            VehicleView *view = editor.vehicleView();
            for (const auto &[preset, name] : {std::pair{VehicleView::Preset::Top, u"route_top.png"_s},
                                               std::pair{VehicleView::Preset::Side, u"route_side.png"_s},
                                               std::pair{VehicleView::Preset::Iso, u"route_iso.png"_s}}) {
                view->setPreset(preset);
                view->fit();
                QApplication::processEvents();
                QVERIFY(view->grab().save(QDir(dir).filePath(name)));
            }
        }
        QVERIFY(report.problems.isEmpty());
    }
};

QTEST_MAIN(TestVehicle)
#include "tst_vehicle.moc"
