// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/SampleHarness.h"
#include "Autosave.h"
#include "Document.h"
#include "Highlighter.h"
#include "LibraryStore.h"
#include "SelectionModel.h"
#include "calc/Bundle.h"
#include "commands/EntityCommands.h"
#include "layout/LayoutScene.h"
#include "layout/LayoutView.h"
#include "schematic/SchematicScene.h"
#include "schematic/SchematicView.h"
#include "io/TbhFile.h"
#include "ui/LibraryDialog.h"
#include "ui/LibraryPartsPages.h"
#include "ui/MainWindow.h"
#include "ui/theme/Theme.h"
#include "ui/properties/LayoutPanels.h"

#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSettings>
#include <QSignalSpy>
#include <QSplitter>
#include <QToolBar>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QApplication>
#include <QMessageBox>
#include <QTabWidget>
#include <QTest>
#include <QTimer>

using namespace tbh;
using namespace tbh::app;
using namespace tbh::testing;

namespace {

Library testLibrary()
{
    Library lib;
    lib.wireTypes = {WireType{u"gxl"_s, u"GXL"_s,
                              {{Gauge{18, GaugeSystem::Awg}, 2.0}, {Gauge{20, GaugeSystem::Awg}, 1.5},
                               {Gauge{10, GaugeSystem::Awg}, 4.0}},
                              true, {}}};
    lib.sleevings = {Sleeving{u"pet-3"_s, u"PET"_s, SleevingKind::Braided, u"1/8 in"_s, 3.2, std::nullopt, true, {}},
                     Sleeving{u"pet-6"_s, u"PET"_s, SleevingKind::Braided, u"1/4 in"_s, 6.4, std::nullopt, true, {}},
                     Sleeving{u"pet-9"_s, u"PET"_s, SleevingKind::Braided, u"3/8 in"_s, 9.5, std::nullopt, true, {}}};
    return lib;
}

// sample() with w1, w2, w4 typed GXL (2.0, 2.0, 1.5 mm): seg1 bundle 3.8266 mm.
Harness typedSample()
{
    Harness h = sample();
    h.info.units = Units::Millimeters;
    for (Wire &w : h.wires) {
        if (w.id == u"w1"_s || w.id == u"w2"_s || w.id == u"w4"_s) {
            w.wireTypeId = u"gxl"_s;
            w.gauge = Gauge{w.id == u"w4"_s ? 20.0 : 18.0, GaugeSystem::Awg};
        }
    }
    return h;
}

QString labelContaining(QWidget *root, const QString &needle)
{
    for (QLabel *label : root->findChildren<QLabel *>()) {
        if (label->text().contains(needle))
            return label->text();
    }
    return {};
}

} // namespace

class TestHighlight : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(u"tbh-tests"_s);
        QCoreApplication::setApplicationName(u"tst_highlight"_s);
        QSettings().clear();
        QDir(Autosave::recoveryDirectory()).removeRecursively(); // no recovery prompt
        QFile::remove(libraryStore::userLibraryPath());
    }

    void highlightDimsBothViews()
    {
        Document document;
        SelectionModel selection(document.model());
        SchematicView schematic(&document, &selection);
        LayoutView layout(&document, &selection);
        Highlighter highlighter(document.model(), &selection);
        QObject::connect(&highlighter, &Highlighter::changed, [&] {
            schematic.schematicScene()->setHighlight(highlighter.current());
            layout.layoutScene()->setHighlight(highlighter.current());
        });
        document.model()->reset(sample());

        Selection s;
        s.connectors.insert(u"sensor"_s);
        selection.setSelection(s);
        QTRY_VERIFY(highlighter.current().has_value());
        SchematicScene *sc = schematic.schematicScene();
        LayoutScene *ls = layout.layoutScene();
        // Related: ECU, sensor, w1, w4, seg1, seg2. Unrelated: lamp, splice, w2, seg3.
        QCOMPARE(sc->connectorItem(u"ecu"_s)->opacity(), 1.0);
        QVERIFY(sc->connectorItem(u"lamp"_s)->opacity() < 0.5);
        QCOMPARE(sc->wireItem(u"w1"_s)->opacity(), 1.0);
        QVERIFY(sc->wireItem(u"w2"_s)->opacity() < 0.5);
        QVERIFY(sc->spliceItem(u"sp"_s)->opacity() < 0.5);
        QCOMPARE(ls->segmentItem(u"seg2"_s)->opacity(), 1.0);
        QVERIFY(ls->segmentItem(u"seg3"_s)->opacity() < 0.5);
        QVERIFY(ls->nodeItem(u"n4"_s)->opacity() < 0.5);

        // Selecting a layout segment highlights its wires in the schematic.
        Selection seg;
        seg.layoutSegments.insert(u"seg3"_s);
        selection.setSelection(seg);
        QTRY_COMPARE(sc->wireItem(u"w2"_s)->opacity(), 1.0);
        QVERIFY(sc->wireItem(u"w1"_s)->opacity() < 0.5);

        // Turning highlight off, or clearing the selection, restores everything.
        highlighter.setEnabled(false);
        QCOMPARE(sc->wireItem(u"w1"_s)->opacity(), 1.0);
        highlighter.setEnabled(true);
        QTRY_VERIFY(sc->wireItem(u"w1"_s)->opacity() < 0.5);
        selection.setSelection({});
        QTRY_COMPARE(sc->wireItem(u"w1"_s)->opacity(), 1.0);
        QCOMPARE(ls->segmentItem(u"seg3"_s)->opacity(), 1.0);
    }

    void splitViewShowsBothEditors()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath(u"split.tbh"_s);
        QVERIFY(io::writeTbhFile(file, typedSample(), nullptr));
        Theme theme;
        MainWindow window(&theme);
        window.show();
        QVERIFY(window.openFile(file));
        auto *tabs = window.findChild<QTabWidget *>();
        auto *schematic = window.findChild<SchematicView *>();
        auto *layout = window.findChild<LayoutView *>();
        auto *split = window.findChild<QAction *>(u"splitViewAction"_s);
        auto *stacked = window.findChild<QAction *>(u"splitStackedAction"_s);
        QVERIFY(split && stacked);

        // Off by default: Schematic, Layout, BOM tabs.
        QVERIFY(!split->isChecked());
        QCOMPARE(tabs->count(), 3);

        split->trigger();
        QCOMPARE(tabs->count(), 2); // "Schematic + Layout", BOM
        auto *splitter = qobject_cast<QSplitter *>(tabs->currentWidget());
        QVERIFY(splitter);
        QCOMPARE(splitter->orientation(), Qt::Horizontal);
        QVERIFY(splitter->isAncestorOf(schematic) && splitter->isAncestorOf(layout));
        QVERIFY(schematic->isVisible() && layout->isVisible());
        for (QToolBar *bar : window.findChildren<QToolBar *>())
            QVERIFY(bar->isVisible());
        QVERIFY(QSettings().value(u"view/split"_s).toBool());
        // Opens about 50/50.
        QTRY_VERIFY(std::abs(splitter->sizes().at(0) - splitter->sizes().at(1)) <= splitter->handleWidth() + 2);
        // Screenshot of the split view and its corner button, light then dark.
        if (const QString out = qEnvironmentVariable("TBH_SCREENSHOT_DIR"); !out.isEmpty()) {
            window.grab().save(out + u"/split-light.png"_s);
            theme.setMode(Theme::Mode::Dark);
            QTest::qWait(20);
            window.grab().save(out + u"/split-dark.png"_s);
            split->setChecked(false);
            QTest::qWait(20);
            window.grab().save(out + u"/split-off-dark.png"_s);
            theme.setMode(Theme::Mode::Light);
            QTest::qWait(20);
            window.grab().save(out + u"/split-off-light.png"_s);
            split->setChecked(true);
            theme.setMode(Theme::Mode::System);
        }

        // One selection highlights in both visible editors.
        Selection s;
        s.connectors.insert(u"sensor"_s);
        window.findChild<SelectionModel *>()->setSelection(s);
        QTRY_VERIFY(schematic->schematicScene()->connectorItem(u"lamp"_s)->opacity() < 0.5);
        QVERIFY(layout->layoutScene()->segmentItem(u"seg3"_s)->opacity() < 0.5);

        // Menu Delete acts on the editor that last had focus: the layout here.
        Selection seg;
        seg.layoutSegments.insert(u"seg3"_s);
        window.findChild<SelectionModel *>()->setSelection(seg);
        layout->setFocus();
        QTRY_VERIFY(layout->hasFocus());
        const auto segments = window.findChild<Document *>()->model()->harness().layoutSegments.size();
        QAction *del = nullptr;
        for (QAction *action : window.findChildren<QAction *>())
            if (action->text() == u"&Delete"_s)
                del = action;
        QVERIFY(del);
        del->trigger();
        QCOMPARE(window.findChild<Document *>()->model()->harness().layoutSegments.size(), segments - 1);

        stacked->trigger();
        QCOMPARE(splitter->orientation(), Qt::Vertical);

        // Back to tabs; the layout stays the shown editor.
        split->trigger();
        QCOMPARE(tabs->count(), 3);
        QVERIFY(tabs->currentWidget()->isAncestorOf(layout));
        QSettings().clear();
    }

    void clickingPinNarrowsSelection()
    {
        Document document;
        SelectionModel selection(document.model());
        SchematicView view(&document, &selection);
        view.resize(1200, 800);
        view.show();
        Harness h = sample();
        h.schematic.placements[u"ecu"_s] = SchematicPlacement{QPointF(0, 0), false, 0, {}};
        document.model()->reset(h);
        QTest::qWait(1);
        view.resetTransform();
        view.centerOn(150, 100);
        ConnectorItem *ecu = view.schematicScene()->connectorItem(u"ecu"_s);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {},
                          view.mapFromScene(ecu->mapToScene(ecu->circuitCellRect(1).center())));
        QCOMPARE(selection.selection().pins, (QSet<QString>{u"ecu/ecu2"_s}));
        QCOMPARE(selection.selection().connectors, (QSet<QString>{u"ecu"_s}));
    }

    // M4 acceptance: sleeving recommendation updates live when gauges change.
    void sleevingRecommendationUpdatesLive()
    {
        Document document;
        document.model()->setUserLibrary(testLibrary());
        document.model()->reset(typedSample());
        SegmentPanel panel(&document);
        panel.show();
        panel.setSegment(u"seg1"_s);
        // seg1: D = 3.8266 mm, needs 4.21 mm with 10 % margin -> PET is the only family.
        QVERIFY2(labelContaining(&panel, u"Recommended: 1/4 in"_s).size() > 0,
                 qPrintable(labelContaining(&panel, u"Recommended"_s)));
        QVERIFY(!labelContaining(&panel, u"Ø 3.8 mm"_s).isEmpty());

        // w4 to 10 AWG (4.0 mm): sum 4 + 4 + 16 = 24; / 0.7 = 34.2857; D = 5.8554 mm;
        // needs 6.441 mm -> 3/8 in (9.5) since 1/4 in (6.4) is now too small.
        Wire w4 = *document.model()->find<Wire>(u"w4"_s);
        w4.gauge = Gauge{10, GaugeSystem::Awg};
        document.undoStack()->push(new UpdateEntityCommand<Wire>(document.model(), w4, u"gauge"_s));
        QVERIFY(!labelContaining(&panel, u"Recommended: 3/8 in"_s).isEmpty());
        QVERIFY(!labelContaining(&panel, u"Ø 5.9 mm"_s).isEmpty());

        // Assign 1/4 in and see it reported as too small.
        LayoutSegment seg = *document.model()->find<LayoutSegment>(u"seg1"_s);
        seg.sleevingId = u"pet-6"_s;
        document.undoStack()->push(new UpdateEntityCommand<LayoutSegment>(document.model(), seg, u"sleeve"_s));
        QVERIFY(!labelContaining(&panel, u"too small"_s).isEmpty());
        // Undoing the gauge change makes it fit again.
        document.undoStack()->undo();
        document.undoStack()->undo();
        Wire back = *document.model()->find<Wire>(u"w4"_s);
        QCOMPARE(back.gauge.value, 20.0);
        document.undoStack()->push(new UpdateEntityCommand<LayoutSegment>(document.model(), seg, u"sleeve"_s));
        QVERIFY(!labelContaining(&panel, u"fits"_s).isEmpty());
    }

    void saveEmbedsUsedLibraryEntries()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"embedded.tbh"_s);
        Document author;
        author.model()->setUserLibrary(testLibrary());
        Harness h = typedSample();
        h.layoutSegments[1].sleevingId = u"pet-9"_s;
        author.model()->reset(h);
        QString error;
        QVERIFY2(author.saveAs(path, &error), qPrintable(error));

        // Another machine with an empty library still resolves the parts.
        Document reader;
        QVERIFY2(reader.open(path, &error), qPrintable(error));
        const Library &lib = reader.model()->library();
        QVERIFY(lib.wireType(u"gxl"_s));
        QVERIFY(lib.sleeving(u"pet-9"_s));
        QVERIFY(!lib.sleeving(u"pet-3"_s)); // unused entries are not embedded
        const Harness &loaded = reader.model()->harness();
        const auto usage = calc::wiresBySegment(loaded, calc::LayoutGraph(loaded));
        QVERIFY(std::abs(calc::bundleDiameter(loaded, lib, usage.value(u"seg1"_s)).diameterMm - 3.826599) < 1e-6);
    }

    void libraryDialogClearsApproximateOnEdit()
    {
        Library lib = testLibrary();
        lib.wireTypes.push_back(WireType{u"txl"_s, u"TXL"_s, {{Gauge{18, GaugeSystem::Awg}, 1.57}}, true, {}});
        LibraryDialog dialog(lib);
        auto named = [](QWidget *parent, const QString &name) -> QWidget * {
            for (QWidget *w : parent->findChildren<QWidget *>()) {
                if (w->accessibleName() == name)
                    return w;
            }
            return nullptr;
        };
        auto *types = qobject_cast<QListWidget *>(named(&dialog, u"Wire types"_s));
        auto *ods = qobject_cast<QTableWidget *>(named(&dialog, u"Outer diameters by gauge"_s));
        QVERIFY(types && ods);
        types->setCurrentRow(1); // TXL
        QCOMPARE(ods->rowCount(), 1);
        ods->item(0, 2)->setText(u"1.60"_s);
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.library().wireType(u"txl"_s)->outerDiameters[0].odMm, 1.60);
        QVERIFY(!dialog.library().wireType(u"txl"_s)->approximate); // edited
        QVERIFY(dialog.library().wireType(u"gxl"_s)->approximate);  // untouched
        QVERIFY(dialog.library().sleeving(u"pet-3"_s)->approximate);

        // Invalid input keeps the dialog open.
        LibraryDialog bad(lib);
        auto *badOds = qobject_cast<QTableWidget *>(named(&bad, u"Outer diameters by gauge"_s));
        badOds->item(0, 2)->setText(u"-1"_s);
        QTimer::singleShot(0, [] {
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (auto *box = qobject_cast<QMessageBox *>(w))
                    box->accept();
            }
        });
        bad.accept();
        QCOMPARE(bad.result(), int(QDialog::Rejected));
    }

    void screenshots()
    {
        const QString out = qEnvironmentVariable("TBH_SCREENSHOT_DIR");
        if (out.isEmpty())
            QSKIP("TBH_SCREENSHOT_DIR not set");
        QVERIFY(libraryStore::saveUserLibrary(libraryStore::defaultLibrary(), nullptr));
        Harness h = typedSample();
        for (Wire &w : h.wires)
            if (w.wireTypeId == u"gxl"_s)
                w.wireTypeId = u"seed-gxl"_s;
        h.schematic.placements[u"ecu"_s] = SchematicPlacement{QPointF(0, 0), false, 0, {}};
        h.schematic.placements[u"sensor"_s] = SchematicPlacement{QPointF(600, 0), false, 0, {}};
        h.schematic.placements[u"lamp"_s] = SchematicPlacement{QPointF(600, 200), false, 0, {}};
        h.schematic.placements[u"sp"_s] = SchematicPlacement{QPointF(400, 300), false, 0, {}};
        h.layoutNodes[1].position = QPointF(300, 0);
        h.layoutNodes[2].position = QPointF(600, 0);
        h.layoutNodes[3].position = QPointF(300, 200);
        h.layoutNodes[4].position = QPointF(550, 200);
        const QString file = out + u"/m4.tbh"_s;
        QVERIFY(io::writeTbhFile(file, h, nullptr));
        Theme theme;
        MainWindow window(&theme);
        window.resize(1500, 900);
        window.show();
        QVERIFY(window.openFile(file));
        auto *selection = window.findChild<SelectionModel *>();
        Selection s;
        s.connectors.insert(u"sensor"_s);
        selection->setSelection(s);
        QTest::qWait(20);
        auto *schematic = window.findChild<SchematicView *>();
        schematic->resetTransform();
        schematic->centerOn(450, 150);
        window.grab().save(out + u"/m4-highlight-schematic.png"_s);
        window.findChild<QTabWidget *>()->setCurrentIndex(1);
        QTest::qWait(20);
        window.findChild<LayoutView *>()->zoomToFit();
        window.grab().save(out + u"/m4-highlight-layout.png"_s);
        Selection seg;
        seg.layoutSegments.insert(u"seg1"_s);
        selection->setSelection(seg);
        QTest::qWait(20);
        window.grab().save(out + u"/m4-segment.png"_s);

        // Twisted cables: a pair and a shielded five-wire cable, on both views.
        {
            Harness tw;
            tw.connectors = {testing::connector(u"j1"_s, 8), testing::connector(u"j2"_s, 8)};
            const QString colors[] = {u"RED"_s, u"BLK"_s, u"GRN"_s, u"WHT"_s, u"BLU"_s, u"YEL"_s, u"ORN"_s, u"BRN"_s};
            for (int i = 1; i <= 8; ++i) {
                Wire w = testing::wire(u"t%1"_s.arg(i), PinRef{u"j1"_s, u"j1%1"_s.arg(i)}, PinRef{u"j2"_s, u"j2%1"_s.arg(i)});
                w.baseColor = colors[i - 1];
                tw.wires.push_back(w);
            }
            tw.wires[1].stripeColor = u"WHT"_s;
            tw.cables = {testing::cable(u"c1"_s, u"TP1"_s, {u"t1"_s, u"t2"_s}),
                         testing::cable(u"c2"_s, u"CAN"_s, {u"t3"_s, u"t4"_s, u"t5"_s, u"t6"_s, u"t7"_s})};
            tw.cables[1].shieldWireId = u"t8"_s;
            tw.schematic.placements[u"j1"_s] = SchematicPlacement{QPointF(0, 0), false, 0, {}};
            tw.schematic.placements[u"j2"_s] = SchematicPlacement{QPointF(500, 0), false, 0, {}};
            tw.layoutNodes = {testing::node(u"n1"_s, LayoutNodeType::Connector, u"j1"_s),
                              testing::node(u"n2"_s, LayoutNodeType::Connector, u"j2"_s)};
            tw.layoutNodes[1].position = QPointF(400, 0);
            tw.layoutSegments = {testing::segment(u"s1"_s, u"n1"_s, u"n2"_s, 1000)};
            const QString twFile = out + u"/twist.tbh"_s;
            QVERIFY(io::writeTbhFile(twFile, tw, nullptr));
            QVERIFY(window.openFile(twFile));
            window.findChild<QTabWidget *>()->setCurrentIndex(0);
            QTest::qWait(20);
            schematic->resetTransform();
            schematic->scale(1.5, 1.5);
            schematic->centerOn(560, 130);
            window.grab().save(out + u"/twist-schematic.png"_s);
            window.findChild<QTabWidget *>()->setCurrentIndex(1);
            QTest::qWait(20);
            auto *layout = window.findChild<LayoutView *>();
            layout->resetTransform();
            layout->scale(4, 4);
            layout->centerOn(200, 0);
            window.grab().save(out + u"/twist-layout.png"_s);
        }
        QFile::remove(libraryStore::userLibraryPath());
    }

    void connectorPartsPages()
    {
        auto named = [](QWidget *parent, const QString &name) -> QWidget * {
            for (QWidget *w : parent->findChildren<QWidget *>()) {
                if (w->accessibleName() == name)
                    return w;
            }
            return nullptr;
        };
        ConnectorPart dt;
        dt.partNumber = u"DT04-2P"_s;
        dt.cavityLabels = {u"1"_s, u"2"_s};
        dt.approximate = true;
        ConnectorPart other;
        other.partNumber = u"X-1"_s;
        other.cavityLabels = {u"1"_s};
        ConnectorPartsPage housings;
        housings.load({dt, other});
        auto *cavities = qobject_cast<QLineEdit *>(named(&housings, u"Cavity labels"_s));
        auto *terminals = qobject_cast<QLineEdit *>(named(&housings, u"Compatible terminals"_s));
        auto *partNumber = qobject_cast<QLineEdit *>(named(&housings, u"Housing part number"_s));
        QVERIFY(cavities && terminals && partNumber);
        QCOMPARE(cavities->text(), u"1, 2"_s); // first housing shown; two labels stay a list
        cavities->setText(u"A1-A3, B1"_s);
        terminals->setText(u"T1, , T2 "_s);
        std::vector<ConnectorPart> stored;
        QString error;
        QVERIFY2(housings.store(&stored, &error), qPrintable(error));
        QCOMPARE(stored[0].cavityLabels, (QStringList{u"A1"_s, u"A2"_s, u"A3"_s, u"B1"_s}));
        QCOMPARE(stored[0].terminals, (QStringList{u"T1"_s, u"T2"_s}));
        QVERIFY(stored[0].approximate); // the dialog decides about the flag
        cavities->setText(u"A1-B3"_s); // a range with two prefixes
        QVERIFY(!housings.store(&stored, &error));
        QVERIFY(!error.isEmpty());
        cavities->setText(u"1-2"_s);
        partNumber->setText(u"X-1"_s); // same as the other housing
        QVERIFY(!housings.store(&stored, &error));
        QVERIFY(error.contains(u"X-1"_s));

        PinPart terminal;
        terminal.partNumber = u"T1"_s;
        terminal.wireMin = Gauge{20, GaugeSystem::Awg};
        terminal.approximate = true;
        PinPartsPage pins;
        pins.load({terminal});
        auto *table = pins.findChild<QTableWidget *>();
        QCOMPARE(table->item(0, PinPartsPage::WireMin)->text(), u"20 AWG"_s);
        table->item(0, PinPartsPage::WireMax)->setText(u"0.5 mm2"_s);
        table->item(0, PinPartsPage::InsulationMax)->setText(u"3.05"_s);
        std::vector<PinPart> storedPins;
        QVERIFY2(pins.store(&storedPins, &error), qPrintable(error));
        QCOMPARE(storedPins[0].wireMax, std::optional<Gauge>(Gauge{0.5, GaugeSystem::Mm2}));
        QCOMPARE(storedPins[0].insulationMaxMm, std::optional<double>(3.05));
        QVERIFY(!storedPins[0].insulationMinMm);
        table->item(0, PinPartsPage::WireMin)->setText(u"thick"_s);
        QVERIFY(!pins.store(&storedPins, &error));
        table->item(0, PinPartsPage::WireMin)->setText(u"18"_s); // no unit: AWG
        table->item(0, PinPartsPage::InsulationMin)->setText(u"-1"_s);
        QVERIFY(!pins.store(&storedPins, &error));

        // In the dialog, edited parts lose "approximate"; untouched ones keep it.
        Library lib;
        lib.connectorParts = {dt};
        lib.pinParts = {terminal};
        LibraryDialog dialog(lib);
        auto *dialogPins = qobject_cast<QTableWidget *>(named(&dialog, u"Terminals, seals and plugs"_s));
        QVERIFY(dialogPins);
        dialogPins->item(0, PinPartsPage::Description)->setText(u"checked against drawing"_s);
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QVERIFY(!dialog.library().pinPart(PinPartKind::Terminal, u"T1"_s)->approximate);
        QVERIFY(dialog.library().connectorPart(u"DT04-2P"_s)->approximate);

        // CSV import adds to the dialog's parts (replacing T1) and reports skipped lines.
        LibraryDialog importing(lib);
        QString summary;
        QVERIFY(importing.importPartsCsv("Type,Part number,Wire from\nterminal,T1,18 AWG\n"
                                         "terminal,T2,20\nrelay,R1,\n",
                                         &summary));
        QVERIFY(summary.contains(u"Line 4"_s));
        auto *importedPins = qobject_cast<QTableWidget *>(named(&importing, u"Terminals, seals and plugs"_s));
        QCOMPARE(importedPins->rowCount(), 2);
        importing.accept();
        QCOMPARE(importing.library().pinPart(PinPartKind::Terminal, u"T1"_s)->wireMin,
                 std::optional<Gauge>(Gauge{18, GaugeSystem::Awg}));
        QVERIFY(!importing.library().pinPart(PinPartKind::Terminal, u"T1"_s)->approximate);
        QVERIFY(importing.library().pinPart(PinPartKind::Terminal, u"T2"_s));
        QVERIFY(!importing.importPartsCsv("nothing here", &summary));

        // Optional look at both tabs with the shipped seed parts.
        const QString out = qEnvironmentVariable("TBH_SCREENSHOT_DIR");
        if (!out.isEmpty()) {
            LibraryDialog seeded(libraryStore::defaultLibrary());
            seeded.resize(1000, 620);
            seeded.show();
            auto *tabs = seeded.findChild<QTabWidget *>();
            tabs->setCurrentIndex(2);
            QTest::qWait(50);
            seeded.grab().save(out + u"/library-connectors.png"_s);
            tabs->setCurrentIndex(3);
            QTest::qWait(50);
            seeded.grab().save(out + u"/library-pin-parts.png"_s);
        }
    }

    void libraryStore()
    {
        const Library seed = libraryStore::defaultLibrary();
        QVERIFY(seed.wireTypes.size() >= 4);
        QVERIFY(seed.sleevings.size() >= 10);
        for (const WireType &t : seed.wireTypes)
            QVERIFY(t.approximate); // shipped values must be marked approximate
        for (const Sleeving &s : seed.sleevings)
            QVERIFY(s.approximate);
        // Connector parts: Deutsch DT / DTM / DTP and AMPSEAL housings, Molex CMC terminals.
        QVERIFY(seed.connectorParts.size() >= 30);
        QVERIFY(seed.pinParts.size() >= 19);
        for (const ConnectorPart &p : seed.connectorParts) {
            QVERIFY2(p.approximate, qPrintable(p.partNumber));
            QVERIFY(!p.cavityLabels.isEmpty());
            // Every compatible part a housing lists is in the seed itself.
            for (PinPartKind kind : {PinPartKind::Terminal, PinPartKind::Seal, PinPartKind::Plug}) {
                for (const QString &number : p.parts(kind))
                    QVERIFY2(seed.pinPart(kind, number), qPrintable(p.partNumber + u" -> "_s + number));
            }
        }
        for (const PinPart &p : seed.pinParts)
            QVERIFY2(p.approximate, qPrintable(p.partNumber));
        // Component parts: sizes from documents, never marked measured, with their source; no
        // port spot is claimed as measured either.
        QVERIFY(seed.componentPart(u"MS3 V3.57 + MS3X"_s));
        for (const ComponentPart &p : seed.componentParts) {
            QVERIFY2(!p.sizeConfirmed && !p.source.isEmpty(), qPrintable(p.partNumber));
            QVERIFY(p.sizeMm.x > 0 && p.sizeMm.y > 0 && p.sizeMm.z > 0);
            for (const ComponentPort &port : p.ports)
                QVERIFY2(!port.positionConfirmed && port.connectorId.isEmpty(), qPrintable(port.name));
        }
        // The MS3's two DB37s are on one end, the MS3X above the main; USB, serial and SD on the
        // other end. The DB15 and MAP barb have no spot (the manual's photos are of a V3.0 case).
        const ComponentPart *ms3 = seed.componentPart(u"MS3 V3.57 + MS3X"_s);
        auto port = [&](const QString &id) {
            return *std::find_if(ms3->ports.begin(), ms3->ports.end(),
                                 [&](const ComponentPort &p) { return p.id == id; });
        };
        QCOMPARE(*port(u"main-db37"_s).face, ComponentFace::End);
        QCOMPARE(*port(u"ms3x-db37"_s).face, ComponentFace::End);
        QVERIFY(*port(u"ms3x-db37"_s).upMm > *port(u"main-db37"_s).upMm);
        for (const QString &id : {u"usb"_s, u"db9"_s, u"sd"_s})
            QVERIFY2(port(id).face == ComponentFace::OtherEnd && port(id).acrossMm, qPrintable(id));
        QVERIFY(!port(u"db15"_s).acrossMm);
        QVERIFY(!port(u"map"_s).face);
        // A user library still holding an earlier seed version of a component part gets the
        // new one; one the user changed is kept.
        const std::vector<ComponentPart> retired = libraryStore::retiredSeedComponentParts();
        QVERIFY(!retired.empty());
        auto earlier = std::find_if(retired.begin(), retired.end(),
                                    [](const ComponentPart &p) { return p.partNumber == u"MS3 V3.57 + MS3X"_s; });
        QVERIFY(earlier != retired.end());
        QVERIFY(*earlier != *ms3);
        Library unedited = seed;
        for (ComponentPart &p : unedited.componentParts) {
            if (p.partNumber == earlier->partNumber)
                p = *earlier;
        }
        QVERIFY(*libraryStore::withSeedUpdates(unedited, seed, retired).componentPart(ms3->partNumber) == *ms3);
        Library changed = unedited;
        for (ComponentPart &p : changed.componentParts) {
            if (p.partNumber == earlier->partNumber)
                p.sizeConfirmed = true;
        }
        QVERIFY(libraryStore::withSeedUpdates(changed, seed, retired).componentPart(ms3->partNumber)->sizeConfirmed);
        // The 1965 Corvair factory parts kept on the car: estimates with their shop manual
        // sources, each with at least one connection; the BCI Group 24 battery has a
        // documented size.
        int corvair = 0;
        for (const ComponentPart &p : seed.componentParts) {
            if (!p.partNumber.startsWith(u"Corvair 65 factory: "_s))
                continue;
            ++corvair;
            QVERIFY2(p.source.contains(u"Shop manual"_s) || p.source.contains(u"OPGI"_s), qPrintable(p.partNumber));
            QVERIFY2(p.source.contains(u"estimated"_s), qPrintable(p.partNumber));
            QVERIFY2(!p.ports.empty() && !p.mountingNotes.isEmpty(), qPrintable(p.partNumber));
        }
        QVERIFY(corvair >= 25);
        const ComponentPart *battery = seed.componentPart(u"BCI Group 24 battery"_s);
        QVERIFY(battery);
        QCOMPARE(battery->sizeMm, (vehicle::Vec3{260, 173, 225}));
        QCOMPARE(battery->ports.size(), size_t(2));
        QVERIFY(seed.componentPart(u"Corvair 65 factory: horn"_s));
        QVERIFY(seed.componentPart(u"Corvair 65 factory: windshield wiper motor, single speed"_s));
        // The EFI build's aftermarket parts: estimates with the build as their source; unchosen
        // parts say so, and only the confirmed injector and the chosen pump carry a maker number.
        int efi = 0;
        for (const ComponentPart &p : seed.componentParts) {
            if (!p.partNumber.startsWith(u"Corvair EFI"_s))
                continue;
            ++efi;
            QVERIFY2(p.source.contains(u"estimated"_s), qPrintable(p.partNumber));
            QVERIFY2(!p.ports.empty() && !p.mountingNotes.isEmpty(), qPrintable(p.partNumber));
            if (p.partNumber.contains(u"(not chosen)"_s))
                QCOMPARE(p.manufacturer, u"Not chosen yet"_s);
        }
        QCOMPARE(efi, 24);
        const ComponentPart *crank = seed.componentPart(u"SNDH-H3P-G01"_s);
        QVERIFY(crank && crank->manufacturer == u"Honeywell"_s);
        QVERIFY(!seed.componentPart(u"Corvair EFI: battery master disconnect (not chosen)"_s));
        const ComponentPart *injector = seed.componentPart(u"0 280 155 890"_s);
        QVERIFY(injector && injector->manufacturer == u"Bosch"_s);
        const ComponentPart *pump = seed.componentPart(u"GSS342G3"_s);
        QVERIFY(pump);
        QCOMPARE(pump->sizeMm.x, 39.0);
        const ComponentPart *tbs = seed.componentPart(u"Corvair EFI: Triumph 955i throttle body set (3)"_s);
        QVERIFY(tbs);
        QCOMPARE(tbs->ports.size(), size_t(3));
        QCOMPARE(tbs->ports.back().kind, PortKind::Vacuum);
        const ComponentPart *eaton = seed.componentPart(u"31S-002-0"_s);
        QVERIFY(eaton);
        QCOMPARE(eaton->ports.size(), size_t(5));
        QCOMPARE(eaton->sizeMm.x, 156.5);
        for (const QString &mate : {u"32006-A22"_s, u"32006-B22"_s, u"32006-C22"_s, u"32006-A12"_s}) {
            const ConnectorPart *c = seed.connectorPart(mate);
            QVERIFY2(c && c->cavityLabels.size() == 8, qPrintable(mate));
        }
        // The front RTMR: cavities and the stud on the base (rear terminal), Metri-Pack 280
        // tangless terminals by wire size.
        const ComponentPart *rtmr = seed.componentPart(u"15305-5-2-4"_s);
        QVERIFY(rtmr);
        QCOMPARE(rtmr->sizeMm.z, 60.3);
        QCOMPARE(rtmr->ports.size(), size_t(3));
        for (const ComponentPort &port : rtmr->ports)
            QVERIFY2(port.face == ComponentFace::Bottom && !port.positionConfirmed, qPrintable(port.name));
        QCOMPARE(seed.connectorPart(u"15305-5-2-4 fuse side"_s)->cavityLabels.size(), qsizetype(10));
        const ConnectorPart *relaySide = seed.connectorPart(u"15305-5-2-4 relay side"_s);
        QCOMPARE(relaySide->cavityLabels.size(), qsizetype(30));
        QCOMPARE(relaySide->cavityLabels.first(), u"B1"_s);
        QCOMPARE(relaySide->cavityLabels.last(), u"D10"_s);
        const PinPart *mp280 = seed.pinPart(PinPartKind::Terminal, u"12110846"_s);
        QVERIFY(mp280 && mp280->wireMin && mp280->wireMax);
        QVERIFY(relaySide->terminals.contains(u"12110845"_s));
        QVERIFY(seed.connectorPart(u"32006-A12"_s)->terminals.contains(u"12110846"_s));
        QVERIFY(seed.connectorPart(u"32006-A22"_s)->terminals.isEmpty()); // tanged: not these
        // An older user library gets the component parts, and keeps its own edits.
        Library older = seed;
        older.componentParts.clear();
        QCOMPARE(libraryStore::withSeedUpdates(older, seed).componentParts, seed.componentParts);
        // A part withdrawn from the seed leaves a user library that holds it as shipped; an
        // edited copy stays.
        {
            const std::vector<ComponentPart> retired = libraryStore::retiredSeedComponentParts();
            auto shipped = std::find_if(retired.begin(), retired.end(), [](const ComponentPart &p) {
                return p.partNumber == u"Corvair EFI: battery master disconnect (not chosen)"_s;
            });
            QVERIFY(shipped != retired.end());
            Library user = seed;
            user.componentParts.push_back(*shipped);
            QVERIFY(!libraryStore::withSeedUpdates(user, seed, retired).componentPart(shipped->partNumber));
            ComponentPart edited = *shipped;
            edited.mountingNotes = u"Mine."_s;
            user.componentParts.back() = edited;
            const Library kept = libraryStore::withSeedUpdates(user, seed, retired);
            QVERIFY(kept.componentPart(edited.partNumber) && kept.componentPart(edited.partNumber)->mountingNotes == u"Mine."_s);
        }
        Library edited = seed;
        edited.componentParts[0].sizeConfirmed = true;
        QVERIFY(libraryStore::withSeedUpdates(edited, seed).componentParts[0].sizeConfirmed);
        const ConnectorPart *dt = seed.connectorPart(u"DT06-4S"_s);
        QVERIFY(dt);
        QCOMPARE(dt->gender, Gender::Female);
        QCOMPARE(dt->cavityLabels.size(), 4);
        // Deutsch housings name their contact size and mate; their terminals are that size and
        // carry a rating with its source; flange receptacles mate with a plug of the seed.
        int flanges = 0;
        for (const ConnectorPart &p : seed.connectorParts) {
            if (!p.family.startsWith(u"Deutsch DT"_s))
                continue;
            QVERIFY2(!p.contactSize.isEmpty() && !p.source.isEmpty(), qPrintable(p.partNumber));
            const ConnectorPart *mate = seed.connectorPart(p.matingPart);
            QVERIFY2(mate, qPrintable(p.partNumber + u" mates with "_s + p.matingPart));
            QCOMPARE(mate->contactSize, p.contactSize);
            QVERIFY(mate->gender != p.gender);
            QCOMPARE(mate->cavityLabels.size(), p.cavityLabels.size());
            flanges += p.panelMount;
            for (const QString &number : p.terminals) {
                const PinPart *t = seed.pinPart(PinPartKind::Terminal, number);
                QVERIFY2(t->contactSize == p.contactSize, qPrintable(p.partNumber + u" -> "_s + number));
                QVERIFY2(t->ratedCurrentA && !t->source.isEmpty(), qPrintable(number));
            }
        }
        QVERIFY(flanges >= 8);
        QCOMPARE(*seed.pinPart(PinPartKind::Terminal, u"0460-202-16141"_s)->ratedCurrentA, 13.0);
        QCOMPARE(*seed.pinPart(PinPartKind::Terminal, u"1060-20-0122"_s)->ratedCurrentA, 7.5);
        QCOMPARE(*seed.pinPart(PinPartKind::Terminal, u"0462-203-12141"_s)->ratedCurrentA, 25.0);

        // Seed updates fill what an older library lacks and keep what the user set.
        Library old = seed;
        old.connectorParts.erase(old.connectorParts.begin() + 1); // DT04-2P-L012
        for (ConnectorPart &p : old.connectorParts) {
            p.contactSize.clear();
            p.matingPart.clear();
            if (p.partNumber == u"DTM04-2P"_s)
                p.terminals = {u"0460-202-20141"_s};
        }
        for (PinPart &p : old.pinParts) {
            p.ratedCurrentA.reset();
            if (p.partNumber == u"0460-202-16141"_s)
                p.ratedCurrentA = 12.0; // the user's own value stays
        }
        const Library updated = libraryStore::withSeedUpdates(old, seed);
        QVERIFY(updated.connectorPart(u"DT04-2P-L012"_s));
        QCOMPARE(updated.connectorPart(u"DT04-2P"_s)->matingPart, u"DT06-2S"_s);
        QVERIFY(updated.connectorPart(u"DTM04-2P"_s)->terminals.contains(u"1060-20-0122"_s));
        QCOMPARE(*updated.pinPart(PinPartKind::Terminal, u"0460-202-16141"_s)->ratedCurrentA, 12.0);
        QCOMPARE(*updated.pinPart(PinPartKind::Terminal, u"0462-201-16141"_s)->ratedCurrentA, 13.0);

        QFile::remove(libraryStore::userLibraryPath());
        QString warning;
        QVERIFY(libraryStore::loadUserLibrary(&warning) == seed); // first run
        QVERIFY(warning.isEmpty());

        QString error;
        QVERIFY2(libraryStore::saveUserLibrary(testLibrary(), &error), qPrintable(error));
        QVERIFY(libraryStore::loadUserLibrary(&warning) == testLibrary());

        QFile file(libraryStore::userLibraryPath());
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("{ not json");
        file.close();
        QVERIFY(libraryStore::loadUserLibrary(&warning) == seed);
        QVERIFY(!warning.isEmpty());

        // A v0.1.0 library (no connector parts) gets the seed parts once, saved to the file;
        // after the user deletes them they stay deleted.
        QSettings().remove(u"library/connectorPartsSeeded"_s);
        QSettings().remove(u"library/seedRevision"_s);
        QVERIFY(libraryStore::saveUserLibrary(testLibrary(), &error));
        warning.clear();
        Library upgraded = libraryStore::loadUserLibrary(&warning);
        QVERIFY(warning.isEmpty());
        QCOMPARE(upgraded.wireTypes, testLibrary().wireTypes);
        QCOMPARE(upgraded.connectorParts.size(), seed.connectorParts.size());
        QVERIFY(libraryStore::loadUserLibrary(&warning) == upgraded); // saved, not added again
        upgraded.connectorParts.clear();
        upgraded.pinParts.clear();
        QVERIFY(libraryStore::saveUserLibrary(upgraded, &error));
        QVERIFY(libraryStore::loadUserLibrary(&warning).connectorParts.empty());
        QFile::remove(libraryStore::userLibraryPath());
    }
};

QTEST_MAIN(TestHighlight)
#include "tst_highlight.moc"
