// SPDX-License-Identifier: GPL-3.0-or-later
#include "Document.h"
#include "layout/LayoutView.h"
#include "SelectionModel.h"
#include "vehicle/SoftRenderer.h"
#include "vehicle/VehicleView.h"

#include <QApplication>
#include <QLabel>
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
};

QTEST_MAIN(TestVehicle)
#include "tst_vehicle.moc"
