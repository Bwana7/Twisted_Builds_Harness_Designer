// SPDX-License-Identifier: GPL-3.0-or-later
#include "Document.h"
#include "calc/VehicleRoute.h"
#include "calc/WireLength.h"
#include "LibraryStore.h"
#include "Preferences.h"
#include "Translations.h"
#include "commands/EditOps.h"
#include "model/Fragment.h"
#include "model/Queries.h"
#include "commands/HarnessCommands.h"
#include "ui/properties/CablePanel.h"
#include "ui/properties/ConnectorPanel.h"

#include <QApplication>
#include <QMessageBox>
#include <QTimer>
#include <QToolButton>
#include <QAbstractItemView>
#include <QClipboard>
#include <QCompleter>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableView>
#include <QUndoStack>

#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace tbh;
using namespace tbh::app;
using namespace Qt::StringLiterals;

namespace {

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

class TestCommands : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Keep tests away from the user's real settings.
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(u"tbh-tests"_s);
        QCoreApplication::setApplicationName(u"tst_commands"_s);
    }

    void init() { QSettings().clear(); }
    void cleanupTestCase() { QSettings().clear(); }

    // Spreadsheet-style editing of several pin cells at once, each one undo step.
    void pinTableBulkEdit()
    {
        Document doc;
        Harness h = doc.model()->harness();
        Connector c;
        c.id = u"c1"_s;
        c.label = u"X1"_s;
        for (int i = 1; i <= 4; ++i)
            c.pins.push_back(Pin{u"p%1"_s.arg(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
        h.connectors.push_back(c);
        doc.model()->reset(h);
        ConnectorPanel panel(&doc);
        panel.setConnector(u"c1"_s);
        auto *table = panel.findChild<QTableView *>();
        QAbstractItemModel *model = table->model();
        auto pins = [&] { return doc.model()->find<Connector>(u"c1"_s)->pins; };
        auto select = [&](int top, int left, int bottom, int right) {
            table->setCurrentIndex(model->index(top, left));
            table->selectionModel()->select(QItemSelection(model->index(top, left), model->index(bottom, right)),
                                            QItemSelectionModel::ClearAndSelect);
        };
        const int undoBase = doc.undoStack()->count();

        // Typing with three terminal cells selected fills all three.
        select(0, PinTableModel::Terminal, 2, PinTableModel::Terminal);
        table->edit(model->index(0, PinTableModel::Terminal));
        auto *editor = table->viewport()->findChild<QLineEdit *>();
        QVERIFY(editor);
        editor->setText(u"T-9"_s);
        QTest::keyClick(editor, Qt::Key_Return);
        // Qt commits the editor on Enter through a queued call.
        QTRY_COMPARE(pins()[0].terminalPartNumber, u"T-9"_s);
        QCOMPARE(pins()[2].terminalPartNumber, u"T-9"_s);
        QVERIFY(pins()[3].terminalPartNumber.isEmpty());
        QCOMPARE(doc.undoStack()->count(), undoBase + 1);

        // Ctrl+C copies the selected block, tab separated, one line per row.
        select(0, PinTableModel::Terminal, 1, PinTableModel::Seal);
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QGuiApplication::clipboard()->text(), u"T-9\t\nT-9\t"_s);

        // One value pastes into every selected cell.
        QGuiApplication::clipboard()->setText(u"S-5"_s);
        select(0, PinTableModel::Seal, 3, PinTableModel::Seal);
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier);
        for (const Pin &pin : pins())
            QCOMPARE(pin.sealPartNumber, u"S-5"_s);
        QCOMPARE(doc.undoStack()->count(), undoBase + 2);

        // A block pastes from the top left selected cell.
        QGuiApplication::clipboard()->setText(u"A\tB\r\nC\tD\r\n"_s);
        select(2, PinTableModel::Terminal, 2, PinTableModel::Terminal);
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(pins()[2].terminalPartNumber, u"A"_s);
        QCOMPARE(pins()[2].sealPartNumber, u"B"_s);
        QCOMPARE(pins()[3].terminalPartNumber, u"C"_s);
        QCOMPARE(pins()[3].sealPartNumber, u"D"_s);

        // Delete clears the selected cells.
        select(0, PinTableModel::Seal, 1, PinTableModel::Seal);
        QTest::keyClick(table, Qt::Key_Delete);
        QVERIFY(pins()[0].sealPartNumber.isEmpty());
        QVERIFY(pins()[1].sealPartNumber.isEmpty());
        QCOMPARE(pins()[2].sealPartNumber, u"B"_s);

        // Space toggles every selected Plug box; a plug part number marks the cavity plugged.
        select(0, PinTableModel::Plug, 1, PinTableModel::Plug);
        QTest::keyClick(table, Qt::Key_Space);
        QVERIFY(pins()[0].isCavityPlug);
        QVERIFY(pins()[1].isCavityPlug);
        QVERIFY(!pins()[2].isCavityPlug);
        QVERIFY(model->setData(model->index(3, PinTableModel::PlugPart), u"PL-7"_s, Qt::EditRole));
        QVERIFY(pins()[3].isCavityPlug);
        QCOMPARE(pins()[3].plugPartNumber, u"PL-7"_s);
        // Unchecking Plug opens the cavity again and clears its plug part number.
        QVERIFY(model->setData(model->index(3, PinTableModel::Plug), int(Qt::Unchecked), Qt::CheckStateRole));
        QVERIFY(!pins()[3].isCavityPlug);
        QVERIFY(pins()[3].plugPartNumber.isEmpty());

        // Each bulk edit is one undo step: type, paste, block paste, delete, plug toggle,
        // plug P/N, unplug = 7 (copying is not an edit).
        QCOMPARE(doc.undoStack()->count() - undoBase, 7);
        doc.undoStack()->undo(); // unplug
        QCOMPARE(pins()[3].plugPartNumber, u"PL-7"_s);
        doc.undoStack()->undo(); // plug P/N
        doc.undoStack()->undo(); // plug toggle
        doc.undoStack()->undo(); // delete
        QCOMPARE(pins()[0].sealPartNumber, u"S-5"_s);
        QCOMPARE(pins()[1].sealPartNumber, u"S-5"_s);
    }

    // Wiring pins by typing where they go; new wires get circuit ids.
    void pinTableWiredColumn()
    {
        Document doc;
        Harness h = doc.model()->harness();
        for (const auto &[id, label, count] : {std::tuple{u"c1"_s, u"X1"_s, 3}, std::tuple{u"c2"_s, u"X2"_s, 2}}) {
            Connector c;
            c.id = id;
            c.label = label;
            for (int i = 1; i <= count; ++i)
                c.pins.push_back(Pin{id + u"p%1"_s.arg(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
            h.connectors.push_back(c);
        }
        doc.model()->reset(h);
        ConnectorPanel panel(&doc);
        panel.setConnector(u"c1"_s);
        QAbstractItemModel *table = panel.findChild<QTableView *>()->model();
        auto *pins = static_cast<PinTableModel *>(table);
        const auto wires = [&] { return doc.model()->harness().wires; };
        const int undoBase = doc.undoStack()->count();

        QVERIFY(table->setData(table->index(0, PinTableModel::Wired), u"x2:1"_s, Qt::EditRole));
        QCOMPARE(wires().size(), size_t(1));
        const Wire first = wires()[0];
        QCOMPARE(first.endA, WireEnd(PinRef{u"c1"_s, u"c1p1"_s}));
        QCOMPARE(first.endB, WireEnd(PinRef{u"c2"_s, u"c2p1"_s}));
        QCOMPARE(first.circuitId, u"C001"_s);
        QCOMPARE(first.baseColor, doc.wireStyle().baseColor);
        QCOMPARE(table->data(table->index(0, PinTableModel::Wired), Qt::DisplayRole).toString(), u"X2 : 1"_s);

        // Names that match nothing change nothing and are reported.
        QSignalSpy notFound(pins, &PinTableModel::connectionsNotFound);
        QVERIFY(!table->setData(table->index(1, PinTableModel::Wired), u"X9 : 1"_s, Qt::EditRole));
        QCOMPARE(notFound.size(), 1);
        QCOMPARE(notFound[0][0].toStringList(), QStringList{u"X9 : 1"_s});
        QCOMPARE(wires().size(), size_t(1));

        // Two cells at once: two new wires, numbered on, one undo step.
        QVERIFY(pins->setCellTexts({{table->index(1, PinTableModel::Wired), u"X2 : 2"_s},
                                    {table->index(2, PinTableModel::Wired), u"X2 : 2"_s}}));
        QCOMPARE(wires().size(), size_t(3));
        QCOMPARE(wires()[1].circuitId, u"C002"_s);
        QCOMPARE(wires()[2].circuitId, u"C003"_s);
        QCOMPARE(doc.undoStack()->count(), undoBase + 2);

        // Naming another end moves the existing wire: same wire, same circuit id.
        QVERIFY(table->setData(table->index(0, PinTableModel::Wired), u"X2 : 2"_s, Qt::EditRole));
        QCOMPARE(wires().size(), size_t(3));
        QCOMPARE(wires()[0].id, first.id);
        QCOMPARE(wires()[0].circuitId, u"C001"_s);
        QCOMPARE(wires()[0].endB, WireEnd(PinRef{u"c2"_s, u"c2p2"_s}));

        doc.undoStack()->undo();
        doc.undoStack()->undo();
        QCOMPARE(wires().size(), size_t(1));
        QCOMPARE(wires()[0].endB, WireEnd(PinRef{u"c2"_s, u"c2p1"_s}));

        // Pasting onto another sheet shows the same connectors and wire there: no copy, and
        // the wire keeps circuit id C001.
        Harness fragment;
        fragment.connectors = {h.connectors[0], h.connectors[1]};
        fragment.wires = {wires()[0]};
        fragment.schematic.placements[Schematic::wireSheetKey(wires()[0].id)] = SchematicPlacement{};
        QString sheet2;
        doc.undoStack()->push(addSheet(doc.model(), &sheet2).release());
        QSet<QString> pasted;
        doc.undoStack()->push(pasteFragment(doc.model(), fragment, QPointF(100, 0), &pasted, sheet2).release());
        QCOMPARE(doc.model()->harness().connectors.size(), size_t(2));
        QCOMPARE(wires().size(), size_t(1));
        QCOMPARE(wires()[0].circuitId, u"C001"_s);
        QVERIFY(wireSheets(doc.model()->harness(), wires()[0]).drawnOn(sheet2));

        // Pasting where the connectors already are makes real copies: the copied wire is a
        // new circuit, C002.
        doc.undoStack()->push(pasteFragment(doc.model(), fragment, QPointF(100, 0), &pasted, sheet2).release());
        QCOMPARE(doc.model()->harness().connectors.size(), size_t(4));
        QCOMPARE(wires().size(), size_t(2));
        QCOMPARE(wires()[1].circuitId, u"C002"_s);
    }

    // Deleting, cutting and pasting wires keeps cables valid, and undo restores them.
    void cablesFollowWireEdits()
    {
        Document doc;
        Harness h;
        Connector a, b;
        a.id = u"a"_s;
        a.label = u"A"_s;
        b.id = u"b"_s;
        b.label = u"B"_s;
        for (Connector *c : {&a, &b}) {
            for (int i = 1; i <= 4; ++i)
                c->pins.push_back(Pin{c->id + u"%1"_s.arg(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
        }
        h.connectors = {a, b};
        for (int i = 1; i <= 4; ++i) {
            Wire w;
            w.id = u"w%1"_s.arg(i);
            w.endA = PinRef{u"a"_s, u"a%1"_s.arg(i)};
            w.endB = PinRef{u"b"_s, u"b%1"_s.arg(i)};
            h.wires.push_back(w);
        }
        // A twisted triple w1-w3 with shield w4.
        Cable cb = cable(u"cb"_s, u"TP"_s, {u"w1"_s, u"w2"_s, u"w3"_s});
        cb.shieldWireId = u"w4"_s;
        h.cables = {cb};
        doc.model()->reset(h);
        QUndoStack *stack = doc.undoStack();
        const auto cables = [&]() -> const std::vector<Cable> & { return doc.model()->harness().cables; };

        // Deleting a conductor and the shield: the cable keeps the other two.
        stack->push(removeItems(doc.model(), {}, {}, {}, {u"w2"_s, u"w4"_s}).release());
        QCOMPARE(cables().size(), size_t(1));
        QCOMPARE(cables()[0].wireIds, (std::vector<QString>{u"w1"_s, u"w3"_s}));
        QVERIFY(!cables()[0].shielded());
        // One more conductor gone: no cable is left.
        stack->push(removeItems(doc.model(), {}, {}, {}, {u"w3"_s}).release());
        QVERIFY(cables().empty());
        stack->undo();
        stack->undo();
        QVERIFY(doc.model()->harness() == h);

        // Cutting a conductor: both pieces stay in the cable, the second right after the first.
        QString piece;
        stack->push(cutWire(doc.model(), u"w2"_s, QPointF(0, 0), QPointF(10, 0), {}, &piece).release());
        QCOMPARE(cables()[0].wireIds, (std::vector<QString>{u"w1"_s, u"w2"_s, piece, u"w3"_s}));
        stack->undo();
        // Cutting the shield: the first piece stays the shield, the second is not in the cb.
        stack->push(cutWire(doc.model(), u"w4"_s, QPointF(0, 0), QPointF(10, 0), {}, &piece).release());
        QCOMPARE(cables()[0], cb);
        stack->undo();
        QVERIFY(doc.model()->harness() == h);

        // Pasting a copy of both connectors copies the cable onto the new wires.
        const Harness fragment = extractFragment(doc.model()->harness(), {u"a"_s, u"b"_s}, {});
        QSet<QString> pasted;
        stack->push(pasteFragment(doc.model(), fragment, QPointF(100, 0), &pasted).release());
        QCOMPARE(cables().size(), size_t(2));
        const Cable &copy = cables()[1];
        QCOMPARE(copy.wireIds.size(), size_t(3));
        QVERIFY(copy.wireIds[0] != u"w1"_s);
        QVERIFY(doc.model()->find<Wire>(copy.wireIds[0]));
        QVERIFY(doc.model()->find<Wire>(copy.shieldWireId));
        QVERIFY(copy.shieldWireId != u"w4"_s);
        stack->undo();
        QVERIFY(doc.model()->harness() == h);
    }

    // Picking a library housing fills the connector; terminal cells offer its parts first.
    // The cable panel keeps its rows at their natural height and shows no stray '&'.
    void cablePanelLayout()
    {
        Document doc;
        Harness h;
        Connector a;
        a.id = u"a"_s;
        a.label = u"A"_s;
        for (int i = 1; i <= 2; ++i)
            a.pins.push_back(Pin{u"a%1"_s.arg(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
        h.connectors = {a};
        Wire w1, w2;
        w1.id = u"w1"_s;
        w1.endA = PinRef{u"a"_s, u"a1"_s};
        w2.id = u"w2"_s;
        w2.endA = PinRef{u"a"_s, u"a2"_s};
        h.wires = {w1, w2};
        h.cables = {cable(u"cb"_s, u"TP1"_s, {u"w1"_s, u"w2"_s})};
        doc.model()->reset(h);

        CablePanel panel(&doc);
        panel.setCable(u"cb"_s);
        panel.resize(400, 1200); // much taller than the rows need
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        for (QLabel *label : panel.findChildren<QLabel *>()) {
            if (label->text().contains(u'&'))
                QVERIFY2(label->buddy(), qPrintable(label->text()));
        }
        QPushButton *addShield = nullptr;
        for (auto *button : panel.findChildren<QPushButton *>()) {
            if (button->text() == u"Add Shield Wire"_s)
                addShield = button;
        }
        QVERIFY(addShield && addShield->isVisible());
        // Rows are not spread over the extra height: the shield button sits in the top half.
        QVERIFY(addShield->mapTo(&panel, QPoint(0, 0)).y() < panel.height() / 2);

        if (const QString out = qEnvironmentVariable("TBH_SCREENSHOT_DIR"); !out.isEmpty())
            panel.grab().save(out + u"/cable-panel.png"_s);
        panel.hide(); // a top-level panel would get a focus-out from its own destructor
    }

    void connectorFromLibraryHousing()
    {
        Document doc;
        Library lib;
        ConnectorPart housing;
        housing.partNumber = u"DT06-4S"_s;
        housing.manufacturer = u"TE Deutsch"_s;
        housing.family = u"Deutsch DT"_s;
        housing.description = u"4-way plug"_s;
        housing.gender = Gender::Female;
        housing.cavityLabels = {u"A"_s, u"B"_s, u"C"_s, u"D"_s};
        housing.terminals = {u"S16"_s};
        ConnectorPart small = housing;
        small.partNumber = u"DT06-2S"_s;
        small.cavityLabels = {u"1"_s, u"2"_s};
        lib.connectorParts = {housing, small};
        PinPart other;
        other.partNumber = u"OTHER"_s;
        PinPart socket;
        socket.partNumber = u"S16"_s;
        lib.pinParts = {other, socket};
        doc.model()->setUserLibrary(lib);

        Harness h = doc.model()->harness();
        Connector c;
        c.id = u"c1"_s;
        c.label = u"X1"_s;
        c.partNumber = u"OLD"_s;
        for (int i = 1; i <= 2; ++i)
            c.pins.push_back(Pin{u"p%1"_s.arg(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
        h.connectors.push_back(c);
        doc.model()->reset(h);
        doc.model()->setUserLibrary(lib);
        ConnectorPanel panel(&doc);
        panel.setConnector(u"c1"_s);
        QLineEdit *partNumber = nullptr;
        for (auto *edit : panel.findChildren<QLineEdit *>()) {
            if (edit->accessibleName() == u"Connector part number"_s)
                partNumber = edit;
        }
        QVERIFY(partNumber);
        const auto connector = [&] { return *doc.model()->find<Connector>(u"c1"_s); };
        const int undoBase = doc.undoStack()->count();

        partNumber->setText(u"dt06-4s"_s); // not exact: kept as typed, nothing filled
        emit partNumber->editingFinished();
        QCOMPARE(connector().partNumber, u"dt06-4s"_s);
        QCOMPARE(connector().pins.size(), size_t(2));

        partNumber->setText(u"DT06-4S"_s);
        emit partNumber->editingFinished();
        QCOMPARE(connector().partNumber, u"DT06-4S"_s);
        QCOMPARE(connector().manufacturer, u"TE Deutsch"_s);
        QCOMPARE(connector().description, u"Deutsch DT, 4-way plug"_s);
        QCOMPARE(connector().gender, Gender::Female);
        QCOMPARE(connector().pins.size(), size_t(4));
        QCOMPARE(connector().pins[0].id, u"p1"_s); // existing pins kept
        QCOMPARE(connector().pins[3].label, u"D"_s);
        QCOMPARE(doc.undoStack()->count(), undoBase + 2); // the typed text, then the housing

        // Terminal cells: the housing's socket first, then the rest of the library.
        auto *pins = static_cast<PinTableModel *>(panel.findChild<QTableView *>()->model());
        const auto choices = pins->partChoices(PinTableModel::Terminal);
        QCOMPARE(choices.size(), size_t(2));
        QCOMPARE(choices[0].partNumber, u"S16"_s);
        QVERIFY(choices[0].madeForHousing);
        QCOMPARE(choices[1].partNumber, u"OTHER"_s);
        QVERIFY(pins->partChoices(PinTableModel::Notes).empty());

        // A smaller housing would lose the wire on pin D: cancelling changes nothing.
        Wire wire;
        wire.id = u"w1"_s;
        wire.endA = PinRef{u"c1"_s, connector().pins[3].id};
        wire.endB = PinRef{u"c1"_s, u"p1"_s};
        doc.undoStack()->push(addWire(doc.model(), wire, {}, u"wire"_s).release());
        QTimer::singleShot(0, [] {
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (auto *box = qobject_cast<QMessageBox *>(w))
                    box->reject();
            }
        });
        partNumber->setText(u"DT06-2S"_s);
        emit partNumber->editingFinished();
        QCOMPARE(connector().partNumber, u"DT06-4S"_s);
        QCOMPARE(connector().pins.size(), size_t(4));
        QCOMPARE(partNumber->text(), u"DT06-4S"_s); // the field shows the connector again

        doc.undoStack()->undo(); // the wire
        doc.undoStack()->undo(); // the housing, one step
        QCOMPARE(connector().partNumber, u"dt06-4s"_s);
        QCOMPARE(connector().pins.size(), size_t(2));
        // Optional look at the housing list and a terminal cell's list.
        const QString out = qEnvironmentVariable("TBH_SCREENSHOT_DIR");
        if (!out.isEmpty()) {
            doc.model()->setUserLibrary(libraryStore::defaultLibrary());
            partNumber->setText(u"DT06-4S"_s);
            emit partNumber->editingFinished();
            panel.resize(420, 700);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            for (auto *button : panel.findChildren<QToolButton *>()) {
                if (button->accessibleName() == u"Show library housings"_s)
                    button->click();
            }
            QTest::qWait(100);
            partNumber->completer()->popup()->grab().save(out + u"/housing-list.png"_s);
            partNumber->completer()->popup()->hide();
            auto *table = panel.findChild<QTableView *>();
            table->edit(table->model()->index(0, PinTableModel::Terminal));
            QTest::qWait(100);
            auto *editor = table->viewport()->findChild<QLineEdit *>();
            QVERIFY(editor && editor->completer());
            editor->completer()->popup()->grab().save(out + u"/terminal-list.png"_s);
        }
    }

    void defaultUnitsPreference()
    {
        QCOMPARE(preferences::defaultUnits(), Units::Inches); // unset -> inches
        QCOMPARE(Document().model()->harness().info.units, Units::Inches);

        preferences::setDefaultUnits(Units::Centimeters);
        QCOMPARE(preferences::defaultUnits(), Units::Centimeters);
        Document doc;
        QCOMPARE(doc.model()->harness().info.units, Units::Centimeters);

        preferences::setDefaultUnits(Units::Millimeters);
        doc.newHarness();
        QCOMPARE(doc.model()->harness().info.units, Units::Millimeters);
    }

    void englishPluralsLoad()
    {
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        installTranslators(*QCoreApplication::instance());
        QCOMPARE(QCoreApplication::translate("tbh::app::LayoutScene", "%n wire(s)", nullptr, 1), u"1 wire"_s);
        QCOMPARE(QCoreApplication::translate("tbh::app::LayoutScene", "%n wire(s)", nullptr, 3), u"3 wires"_s);
        QCOMPARE(QCoreApplication::translate("tbh::app::SegmentPanel", "%n wire(s) pass through this segment:",
                                             nullptr, 1),
                 u"1 wire passes through this segment:"_s);
    }

    void setHarnessInfoUndoRedo()
    {
        Document doc;
        const HarnessInfo before = doc.model()->harness().info;
        HarnessInfo after = before;
        after.name = u"Renamed"_s;
        after.units = Units::Centimeters;
        after.description = u"desc"_s;

        doc.undoStack()->push(new SetHarnessInfoCommand(doc.model(), after));
        QVERIFY(doc.model()->harness().info == after);
        QVERIFY(doc.isModified());

        doc.undoStack()->undo();
        QVERIFY(doc.model()->harness().info == before);
        QVERIFY(!doc.isModified());

        doc.undoStack()->redo();
        QVERIFY(doc.model()->harness().info == after);
    }

    void modulesAndMates()
    {
        Document doc;
        Harness h;
        for (const QString &id : {u"a"_s, u"b"_s, u"c"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            c.pins = {Pin{id + u"1"_s, u"1"_s, {}, {}, {}, false, {}, {}, {}}};
            h.connectors.push_back(c);
        }
        Splice sp;
        sp.id = u"sp"_s;
        h.splices = {sp};
        h.modules = {Module{u"m1"_s, u"Engine"_s, {}, {}, {}}, Module{u"m2"_s, u"Body"_s, {}, {}, {}}};
        doc.model()->reset(h);
        HarnessModel *model = doc.model();
        auto mateOf = [&](const QString &id) { return model->find<Connector>(id)->mateId; };

        // A mates with B: both name each other.
        doc.undoStack()->push(setMate(model, u"a"_s, u"b"_s).release());
        QCOMPARE(mateOf(u"a"_s), u"b"_s);
        QCOMPARE(mateOf(u"b"_s), u"a"_s);
        QVERIFY(!setMate(model, u"a"_s, u"b"_s)); // no change
        QVERIFY(!setMate(model, u"a"_s, u"a"_s)); // not with itself
        // C takes B: A is let go. One undo step puts it back.
        doc.undoStack()->push(setMate(model, u"c"_s, u"b"_s).release());
        QCOMPARE(mateOf(u"a"_s), QString());
        QCOMPARE(mateOf(u"b"_s), u"c"_s);
        QCOMPARE(mateOf(u"c"_s), u"b"_s);
        doc.undoStack()->undo();
        QCOMPARE(mateOf(u"a"_s), u"b"_s);
        QCOMPARE(mateOf(u"c"_s), QString());
        // Deleting B lets A go; a copy of A alone comes without a mate, a copy of both mated.
        doc.undoStack()->push(removeItems(model, {u"b"_s}, {}, {}, {}).release());
        QCOMPARE(mateOf(u"a"_s), QString());
        doc.undoStack()->undo();
        QCOMPARE(mateOf(u"a"_s), u"b"_s);
        Harness alone = extractFragment(model->harness(), {u"a"_s}, {}, {});
        assignNewIds(alone);
        QCOMPARE(alone.connectors.front().mateId, QString());
        Harness pair = extractFragment(model->harness(), {u"a"_s, u"b"_s}, {}, {});
        assignNewIds(pair);
        QCOMPARE(pair.connectors[0].mateId, pair.connectors[1].id);
        QCOMPARE(pair.connectors[1].mateId, pair.connectors[0].id);
        doc.undoStack()->push(setMate(model, u"b"_s, {}).release()); // unmate
        QCOMPARE(mateOf(u"a"_s), QString());
        QCOMPARE(mateOf(u"b"_s), QString());

        // Modules: set on several items at once, then delete a module.
        doc.undoStack()->push(setModule(model, {u"a"_s, u"b"_s}, {u"sp"_s}, {}, u"m1"_s).release());
        QCOMPARE(model->find<Connector>(u"b"_s)->moduleId, u"m1"_s);
        QCOMPARE(model->find<Splice>(u"sp"_s)->moduleId, u"m1"_s);
        QVERIFY(!setModule(model, {u"a"_s}, {}, {}, u"m1"_s)); // already there
        doc.undoStack()->push(removeModule(model, u"m1"_s).release());
        QCOMPARE(model->harness().modules.size(), size_t(1));
        QCOMPARE(model->find<Connector>(u"a"_s)->moduleId, QString());
        QCOMPARE(model->find<Splice>(u"sp"_s)->moduleId, QString());
        doc.undoStack()->undo();
        QCOMPARE(model->harness().modules.size(), size_t(2));
        QCOMPARE(model->find<Connector>(u"a"_s)->moduleId, u"m1"_s);
    }

    // A bulkhead from the seed library cuts every wire through the segment, splits the
    // segment and a cable through it, and comes back out in one undo step.
    void insertBulkheadCutsWiresAndSegment()
    {
        Document doc;
        HarnessModel *model = doc.model();
        model->setUserLibrary(libraryStore::defaultLibrary());
        Harness h;
        for (const QString &id : {u"ecu"_s, u"eng"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            c.moduleId = id == u"ecu"_s ? u"body"_s : u"engine"_s;
            for (int i = 1; i <= 12; ++i)
                c.pins.push_back(Pin{id + QString::number(i), QString::number(i), {}, {}, {}, false, {}, {}, {}});
            h.connectors.push_back(c);
            h.schematic.placements[id] = SchematicPlacement{QPointF(id == u"ecu"_s ? 0 : 800, 0), false, 0, {}, {}, {}};
        }
        h.modules = {Module{u"body"_s, u"Body"_s, {}, {}, {}}, Module{u"engine"_s, u"Engine"_s, {}, {}, {}}};
        // w1 18 AWG 5 A, w2 20 AWG (no current), w3 14 AWG 10 A; w4/w5 a 20 AWG twisted pair.
        const std::vector<std::pair<double, std::optional<double>>> sizes{
            {18, 5.0}, {20, std::nullopt}, {14, 10.0}, {20, 0.1}, {20, 0.1}};
        for (size_t i = 0; i < sizes.size(); ++i) {
            Wire w;
            w.id = u"w"_s + QString::number(i + 1);
            w.name = u"CIRCUIT "_s + QString::number(i + 1);
            w.circuitId = u"C00"_s + QString::number(i + 1);
            w.baseColor = u"RED"_s;
            w.endA = PinRef{u"ecu"_s, u"ecu"_s + QString::number(i + 1)};
            w.endB = PinRef{u"eng"_s, u"eng"_s + QString::number(i + 1)};
            w.gauge = Gauge{sizes[i].first, GaugeSystem::Awg};
            w.currentA = sizes[i].second;
            h.wires.push_back(w);
        }
        std::swap(h.wires[1].endA, h.wires[1].endB); // w2 runs ENGINE to ECU
        Cable pair;
        pair.id = u"tp"_s;
        pair.label = u"TP1"_s;
        pair.wireIds = {u"w4"_s, u"w5"_s};
        h.cables = {pair};
        h.layoutNodes = {LayoutNode{u"n1"_s, LayoutNodeType::Connector, u"ecu"_s, QPointF(0, 0), {}, {}},
                         LayoutNode{u"n2"_s, LayoutNodeType::Connector, u"eng"_s, QPointF(500, 0), {}, {}}};
        LayoutSegment seg;
        seg.id = u"seg"_s;
        seg.nodeA = u"n1"_s;
        seg.nodeB = u"n2"_s;
        seg.lengthMm = 1000;
        seg.label = u"Trunk"_s;
        h.layoutSegments = {seg};
        LayoutAccessory tie;
        tie.id = u"tie"_s;
        tie.kind = AccessoryKind::Tie;
        tie.segmentId = u"seg"_s;
        tie.offsetMm = 700;
        h.accessories = {tie};
        model->reset(h);

        std::vector<QString> through;
        for (const calc::CrossingWire &c : calc::wiresThroughSegment(model->harness(), u"seg"_s))
            through.push_back(c.wireId);
        QCOMPARE(through.size(), size_t(5));
        const calc::BulkheadPlan plan = calc::planBulkhead(model->harness(), model->library(), through, {});
        QVERIFY2(plan.usable(), qPrintable(plan.problems.join(u'\n')));
        // 14 AWG needs DT (size 16); every wire fits DT: one housing, 5 wires + a spare.
        QCOMPARE(plan.housings.size(), size_t(1));
        QCOMPARE(plan.housings[0].receptacle.partNumber, u"DT04-6P-L012"_s);

        BulkheadPlacement where;
        where.segmentId = u"seg"_s;
        where.distanceFromAMm = 400;
        where.panel = u"Firewall"_s;
        where.moduleA = u"body"_s;
        where.moduleB = u"engine"_s;
        QSet<QString> added;
        doc.undoStack()->push(insertBulkhead(model, plan, where, &added).release());
        const Harness &after = model->harness();
        QCOMPARE(added.size(), qsizetype(2));
        const Connector *jack = nullptr;
        const Connector *plug = nullptr;
        for (const Connector &c : after.connectors) {
            if (c.label == u"BH1-J"_s)
                jack = &c;
            if (c.label == u"BH1-P"_s)
                plug = &c;
        }
        QVERIFY(jack && plug);
        QCOMPARE(jack->mateId, plug->id);
        QCOMPARE(plug->mateId, jack->id);
        QCOMPARE(jack->partNumber, u"DT04-6P-L012"_s);
        QCOMPARE(plug->partNumber, u"DT06-6S"_s);
        QCOMPARE(jack->panel, u"Firewall"_s);
        QCOMPARE(jack->moduleId, u"body"_s); // the receptacle faces node A (ECU) by default
        QCOMPARE(plug->moduleId, u"engine"_s);
        QCOMPARE(jack->pins[5].isCavityPlug, true); // the spare
        QCOMPARE(after.wires.size(), size_t(10));
        // w1 keeps its ECU end and now ends on the jack; its other half runs plug to ENGINE.
        const Wire *w1 = model->find<Wire>(u"w1"_s);
        QCOMPARE(std::get<PinRef>(w1->endB).connectorId, jack->id);
        QVERIFY(!w1->routeSegmentIds.size());
        // w2 runs ENGINE to ECU: it keeps its ENGINE end and ends on the plug.
        QCOMPARE(std::get<PinRef>(model->find<Wire>(u"w2"_s)->endB).connectorId, plug->id);
        QSet<QString> circuitIds;
        for (const Wire &w : after.wires)
            circuitIds.insert(w.circuitId);
        QCOMPARE(circuitIds.size(), qsizetype(10));
        // Terminals as planned: the 14 AWG wire on the 14 AWG pin and socket.
        const QString cavity14 = [&] {
            for (const calc::BulkheadCavity &cv : plan.housings[0].cavities) {
                if (cv.wireId == u"w3"_s)
                    return cv.cavity;
            }
            return QString();
        }();
        for (const Pin &p : jack->pins) {
            if (p.label == cavity14)
                QCOMPARE(p.terminalPartNumber, u"0460-215-16141"_s);
        }
        // The segment ends at the cut; the rest and the tie past it moved onto a new one.
        QCOMPARE(model->find<LayoutSegment>(u"seg"_s)->lengthMm, 400.0);
        QCOMPARE(after.layoutSegments.size(), size_t(2));
        QCOMPARE(after.layoutSegments[1].lengthMm, 600.0);
        QCOMPARE(after.layoutSegments[1].label, u"Trunk (2)"_s);
        QCOMPARE(model->find<LayoutAccessory>(u"tie"_s)->segmentId, after.layoutSegments[1].id);
        QCOMPARE(model->find<LayoutAccessory>(u"tie"_s)->offsetMm, 300.0);
        // The pair is two cables now, one on each side.
        QCOMPARE(after.cables.size(), size_t(2));
        QCOMPARE(after.cables[1].label, u"TP1'"_s);
        // Every wire routes, stays in its module, and mates.
        for (const calc::Problem &p : calc::findProblems(after, model->library())) {
            QVERIFY2(p.kind != calc::Problem::Kind::UnroutedWire && p.kind != calc::Problem::Kind::ModuleCrossing
                         && p.kind != calc::Problem::Kind::MateMismatch
                         && p.kind != calc::Problem::Kind::DuplicateCircuitId
                         && p.kind != calc::Problem::Kind::CableSplit && p.kind != calc::Problem::Kind::PartMismatch,
                     qPrintable(p.message));
        }
        doc.undoStack()->undo();
        QVERIFY(model->harness() == h);

        // A 22 AWG wire DT cannot take: DTM gets it, so two mated pairs side by side, joined
        // to the cut by branch points.
        Harness h2 = h;
        h2.wires[3].gauge = Gauge{22, GaugeSystem::Awg};
        model->reset(h2);
        const calc::BulkheadPlan two = calc::planBulkhead(model->harness(), model->library(), through, {});
        QVERIFY2(two.usable(), qPrintable(two.problems.join(u'\n')));
        QCOMPARE(two.housings.size(), size_t(2));
        BulkheadPlacement unnamed = where;
        unnamed.moduleA.clear();
        unnamed.moduleB.clear();
        doc.undoStack()->push(insertBulkhead(model, two, unnamed).release());
        QCOMPARE(model->harness().connectors.size(), size_t(6));
        // One bulkhead: the halves on each side share a new module, whichever housing.
        {
            QSet<QString> sideJ, sideP;
            for (const Connector &c : model->harness().connectors) {
                if (c.label.endsWith(u"-J"_s))
                    sideJ << c.moduleId;
                else if (c.label.endsWith(u"-P"_s))
                    sideP << c.moduleId;
            }
            QCOMPARE(sideJ.size(), qsizetype(1));
            QCOMPARE(sideP.size(), qsizetype(1));
            QVERIFY(!sideJ.contains(QString()) && sideJ != sideP);
            // The sides' items were in modules already (body, engine): the halves join them.
            QCOMPARE(model->harness().modules.size(), h2.modules.size());
            doc.undoStack()->undo();
            // With no modules anywhere, each side gets one new module for all its halves.
            Harness bare = h2;
            bare.modules.clear();
            for (Connector &c : bare.connectors)
                c.moduleId.clear();
            for (Splice &sp : bare.splices)
                sp.moduleId.clear();
            for (FreeEnd &f : bare.freeEnds)
                f.moduleId.clear();
            model->reset(bare);
            doc.undoStack()->push(insertBulkhead(model, two, unnamed).release());
            QCOMPARE(model->harness().modules.size(), size_t(2));
            QSet<QString> j, pl;
            for (const Connector &c : model->harness().connectors) {
                if (c.label.endsWith(u"-J"_s))
                    j << c.moduleId;
                else if (c.label.endsWith(u"-P"_s))
                    pl << c.moduleId;
            }
            QCOMPARE(j.size(), qsizetype(1));
            QCOMPARE(pl.size(), qsizetype(1));
            QVERIFY(!j.contains(QString()) && !pl.contains(QString()) && j != pl);
            doc.undoStack()->undo();
            QVERIFY(model->harness() == bare);
            model->reset(h2);
            doc.undoStack()->push(insertBulkhead(model, two, unnamed).release());
        }
        for (const calc::Problem &p : calc::findProblems(model->harness(), model->library())) {
            QVERIFY2(p.kind != calc::Problem::Kind::UnroutedWire && p.kind != calc::Problem::Kind::ModuleCrossing
                         && p.kind != calc::Problem::Kind::MateMismatch,
                     qPrintable(p.message));
        }
        QCOMPARE(nextBulkheadLabel(model->harness()), u"BH3"_s);
        doc.undoStack()->undo();
        QVERIFY(model->harness() == h2);

        // In the vehicle: ECU in front of a firewall at x = 1000, ENGINE behind it, the
        // segment routed through two points. The bulkhead goes where the route meets the
        // firewall: both halves are placed there and the route points split between the
        // segments on either side, so nothing crosses the panel any more.
        vehicle::Package body;
        body.id = u"test-body"_s;
        for (const auto &[id, y, z] : {std::tuple{u"a"_s, -800.0, 250.0}, std::tuple{u"b"_s, 800.0, 250.0},
                                       std::tuple{u"c"_s, 800.0, 950.0}, std::tuple{u"d"_s, -800.0, 950.0}}) {
            vehicle::RefPoint p;
            p.id = id;
            p.mm = {1000, y, z};
            body.points.push_back(p);
        }
        vehicle::Panel firewall;
        firewall.id = u"firewall"_s;
        firewall.name = u"Firewall"_s;
        firewall.points = {u"a"_s, u"b"_s, u"c"_s, u"d"_s};
        body.panels = {firewall};
        Harness h3 = h;
        h3.layoutNodes[0].vehiclePos = vehicle::Vec3{400, 0, 600};
        h3.layoutNodes[1].vehiclePos = vehicle::Vec3{1600, 300, 600};
        h3.layoutSegments[0].vehiclePath = {{800, 0, 600}, {1600, 0, 600}};
        model->reset(h3);
        const std::vector<calc::PanelCrossing> crossing = calc::panelCrossings(model->harness(), body);
        QCOMPARE(crossing.size(), size_t(1));
        QCOMPARE(crossing[0].alongMm, 600.0); // 400 to x 800, then 200 more
        where.vehicleAlongMm = crossing[0].alongMm;
        QSet<QString> inVehicle;
        doc.undoStack()->push(insertBulkhead(model, plan, where, &inVehicle).release());
        for (const LayoutNode &n : model->harness().layoutNodes) {
            if (!inVehicle.contains(n.refId))
                continue;
            QVERIFY(n.vehiclePos);
            QCOMPARE(n.vehiclePos->x, 1000.0);
            QCOMPARE(n.vehiclePos->y, 0.0);
            QCOMPARE(n.vehiclePos->z, 600.0);
        }
        const LayoutSegment *before = model->find<LayoutSegment>(u"seg"_s);
        QCOMPARE(before->vehiclePath.size(), size_t(1));
        QCOMPARE(before->vehiclePath[0].x, 800.0);
        QCOMPARE(*calc::segmentLength3dMm(model->harness(), *before), 600.0);
        const LayoutSegment &rest = model->harness().layoutSegments[1];
        QCOMPARE(rest.vehiclePath.size(), size_t(1));
        QCOMPARE(rest.vehiclePath[0].x, 1600.0);
        QCOMPARE(*calc::segmentLength3dMm(model->harness(), rest), 600.0 + 300.0);
        QVERIFY(calc::panelCrossings(model->harness(), body).empty());
        doc.undoStack()->undo();
        QVERIFY(model->harness() == h3);
    }

    void removingAConnectorTakesItOffItsComponent()
    {
        Document doc;
        HarnessModel *model = doc.model();
        Harness h;
        for (const QString &id : {u"main"_s, u"aux"_s}) {
            Connector c;
            c.id = id;
            c.label = id.toUpper();
            h.connectors.push_back(c);
        }
        Component ecu;
        ecu.id = u"ecu"_s;
        ecu.name = u"ECU"_s;
        ecu.sizeMm = {200, 100, 40};
        for (const QString &id : {u"main"_s, u"aux"_s}) {
            ComponentPort p;
            p.id = id;
            p.name = id;
            p.connectorId = id;
            ecu.ports.push_back(p);
        }
        h.components = {ecu};
        model->reset(h);
        doc.undoStack()->push(removeItems(model, {u"aux"_s}, {}, {}, {}, {}, {}).release());
        QCOMPARE(model->harness().components[0].ports.size(), size_t(2)); // the port stays, empty
        QCOMPARE(model->harness().components[0].ports[0].connectorId, u"main"_s);
        QVERIFY(model->harness().components[0].ports[1].connectorId.isEmpty());
        doc.undoStack()->undo();
        QVERIFY(model->harness() == h);
    }

    void documentSaveOpenClearsHistory()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"doc.tbh"_s);
        Document doc;
        QSignalSpy modified(&doc, &Document::modifiedChanged);
        HarnessInfo info = doc.model()->harness().info;
        info.name = u"Saved"_s;
        doc.undoStack()->push(new SetHarnessInfoCommand(doc.model(), info));
        QCOMPARE(modified.count(), 1);

        QString error;
        QVERIFY2(doc.saveAs(path, &error), qPrintable(error));
        QVERIFY(!doc.isModified());
        QCOMPARE(doc.filePath(), path);

        Document other;
        QVERIFY2(other.open(path, &error), qPrintable(error));
        QCOMPARE(other.model()->harness().info.name, u"Saved"_s);
        QCOMPARE(other.undoStack()->count(), 0);
        QVERIFY(!other.isModified());

        other.newHarness();
        QVERIFY(other.filePath().isEmpty());
        QVERIFY(other.model()->harness().createdAt.isValid());
    }
};

QTEST_MAIN(TestCommands)
#include "tst_commands.moc"
