// SPDX-License-Identifier: GPL-3.0-or-later
#include "SampleHarness.h"
#include "bom/Bom.h"
#include "bom/BomCsv.h"

#include <QTest>

using namespace tbh;
using namespace tbh::bom;
using namespace tbh::testing;

namespace {

const PartLine *findPart(const Bom &bom, PartCategory category, const QString &pn)
{
    for (const PartLine &p : bom.parts) {
        if (p.category == category && p.partNumber == pn)
            return &p;
    }
    return nullptr;
}

} // namespace

class TestBom : public QObject
{
    Q_OBJECT

private slots:
    void wireTotals()
    {
        const Bom bom = buildBom(bomSample(), bomLibrary());
        QCOMPARE(bom.wires.size(), size_t(2));
        const WireLine &red = bom.wires[0];
        QCOMPARE(red.baseColor, u"RED"_s);
        QCOMPARE(red.pieces, 2);
        QCOMPARE(red.lengthMm, 1270.0);          // 810 + 460
        QCOMPARE(red.lengthWithWasteMm, 1333.5); // 1270 * 1.05
        QCOMPARE(red.piecesWithoutLength, 0);
        const WireLine &black = bom.wires[1];
        QCOMPARE(black.pieces, 3);
        QCOMPARE(black.lengthMm, 1105.0);           // 105 + 1000; w5 unrouted
        QCOMPARE(black.lengthWithWasteMm, 1160.25); // 1105 * 1.05
        QCOMPARE(black.piecesWithoutLength, 1);
    }

    void wasteFactorFromSettings()
    {
        Harness h = bomSample();
        h.settings.wasteFactorWirePercent = 10;
        h.settings.wasteFactorSleevingPercent = 0;
        const Bom bom = buildBom(h, bomLibrary());
        QCOMPARE(bom.wires[0].lengthWithWasteMm, 1397.0); // 1270 * 1.10
        QCOMPARE(bom.sleeving[0].lengthWithWasteMm, 750.0);
    }

    void cutList()
    {
        const Bom bom = buildBom(bomSample(), bomLibrary());
        QCOMPARE(bom.cutList.size(), size_t(5));
        QCOMPARE(bom.cutList[0].cutMm, std::optional<double>(810.0));
        QCOMPARE(bom.cutList[0].endA, u"ECU : 1"_s);
        QCOMPARE(bom.cutList[0].endB, u"SENSOR : 1"_s);
        QVERIFY(bom.cutList[3].overridden);
        QCOMPARE(bom.cutList[3].cutMm, std::optional<double>(1000.0));
        QVERIFY(!bom.cutList[4].cutMm); // w5 not routed
    }

    void sleevingTotals()
    {
        const Bom bom = buildBom(bomSample(), bomLibrary());
        QCOMPARE(bom.sleeving.size(), size_t(3));
        QCOMPARE(bom.sleeving[0].sizeLabel, u"1/4 in"_s);
        QCOMPARE(bom.sleeving[0].pieces, 2);
        QCOMPARE(bom.sleeving[0].lengthMm, 750.0);          // 300 + 450
        QCOMPARE(bom.sleeving[0].lengthWithWasteMm, 787.5); // 750 * 1.05
        QCOMPARE(bom.sleeving[1].lengthWithWasteMm, 126.0); // 120 * 1.05
        QVERIFY(!bom.sleeving[2].known);                    // id not in the library
        QCOMPARE(bom.sleeving[2].lengthMm, 80.0);
    }

    void parts()
    {
        const Bom bom = buildBom(bomSample(), bomLibrary());
        QCOMPARE(findPart(bom, PartCategory::Connector, u"ECU-PN"_s)->quantity, 1);
        QCOMPARE(findPart(bom, PartCategory::Connector, u"ECU-PN"_s)->description, u"ECU header"_s);
        const PartLine *noPn = findPart(bom, PartCategory::Connector, {});
        QCOMPARE(noPn->quantity, 2);
        QCOMPARE(noPn->references, (QStringList{u"SENSOR"_s, u"LAMP"_s}));
        // Terminals: T-1 on ecu1-3, T-2 on sensor1-2, ring RING-6 on w3; missing on ecu4, lamp1.
        QCOMPARE(findPart(bom, PartCategory::Terminal, u"T-1"_s)->quantity, 3);
        QCOMPARE(findPart(bom, PartCategory::Terminal, u"T-2"_s)->quantity, 2);
        QCOMPARE(findPart(bom, PartCategory::Terminal, u"RING-6"_s)->quantity, 1);
        QCOMPARE(findPart(bom, PartCategory::Terminal, {})->quantity, 2);
        QCOMPARE(findPart(bom, PartCategory::Terminal, {})->references, (QStringList{u"ECU : 4"_s, u"LAMP : 1"_s}));
        QCOMPARE(findPart(bom, PartCategory::Seal, u"S-1"_s)->quantity, 2);
        // ecu5 is a cavity plug (no seal): counted from its plug part number.
        QCOMPARE(findPart(bom, PartCategory::CavityPlug, u"PLUG-1"_s)->quantity, 1);
        QCOMPARE(findPart(bom, PartCategory::Splice, u"SPL-1"_s)->quantity, 1);
        // Order: category, then part number, "(no part number)" last.
        QCOMPARE(bom.parts.front().category, PartCategory::Connector);
        QCOMPARE(bom.parts.front().partNumber, u"ECU-PN"_s);
        QVERIFY(bom.parts[1].partNumber.isEmpty());
    }

    void factoryItemsAreNotCounted()
    {
        // An add-on to a factory harness: SENSOR is a factory connector; w1, w2 and w3 are
        // factory wires, so splice S1 and the ring terminal (only factory wires) exist too.
        // w4 (ECU 3 to SENSOR 2, override 1000 mm) and w5 (ECU 4 to LAMP, unrouted) are built.
        Harness h = bomSample();
        h.connectors[1].factory = true;
        for (Wire &w : h.wires)
            w.factory = w.id == u"w1"_s || w.id == u"w2"_s || w.id == u"w3"_s;
        h.freeEnds.push_back(FreeEnd{u"cut"_s, FreeEndKind::Cut, {}, u"X-1"_s, {}});
        const Bom bom = buildBom(h, bomLibrary());

        QCOMPARE(bom.cutList.size(), size_t(2));
        QCOMPARE(bom.cutList[0].wireId, u"w4"_s);
        QCOMPARE(bom.cutList[1].wireId, u"w5"_s);
        QCOMPARE(bom.wires.size(), size_t(1)); // the red group (w1, w2) is all factory
        QCOMPARE(bom.wires[0].pieces, 2);
        QCOMPARE(bom.wires[0].lengthMm, 1000.0); // w4's override; w5 unrouted
        QCOMPARE(bom.wires[0].piecesWithoutLength, 1);

        QCOMPARE(findPart(bom, PartCategory::Connector, u"ECU-PN"_s)->quantity, 1);
        QCOMPARE(findPart(bom, PartCategory::Connector, {})->references, (QStringList{u"LAMP"_s}));
        // Terminals only where a built wire lands: ecu3 (T-1), SENSOR pin 2 (T-2, in the
        // factory housing), and ecu4, lamp1 without a part number.
        QCOMPARE(findPart(bom, PartCategory::Terminal, u"T-1"_s)->quantity, 1);
        QCOMPARE(findPart(bom, PartCategory::Terminal, u"T-2"_s)->references, (QStringList{u"SENSOR : 2"_s}));
        QCOMPARE(findPart(bom, PartCategory::Terminal, {})->quantity, 2);
        QVERIFY(!findPart(bom, PartCategory::Terminal, u"RING-6"_s)); // only w3, a factory wire
        QVERIFY(!findPart(bom, PartCategory::Terminal, u"X-1"_s));    // cut ends never count
        QVERIFY(!findPart(bom, PartCategory::Seal, u"S-1"_s));        // ecu1, ecu2: factory wires
        QCOMPARE(findPart(bom, PartCategory::CavityPlug, u"PLUG-1"_s)->quantity, 1);
        QVERIFY(!findPart(bom, PartCategory::Splice, u"SPL-1"_s));
    }

    void factorySleevingOnlyWhenAddedByTheBuild()
    {
        // Factory wires w1, w2, w3 as in factoryItemsAreNotCounted. w4 (built) runs seg1 and
        // seg2, so those count. seg3 carries only w2 and w3, seg4 only w3: factory-only, so
        // their sleeving (seg3 "hs" 120, seg4 "missing" 80) is the factory harness's own.
        Harness h = bomSample();
        h.connectors[1].factory = true;
        for (Wire &w : h.wires)
            w.factory = w.id == u"w1"_s || w.id == u"w2"_s || w.id == u"w3"_s;
        LayoutAccessory tie;
        tie.id = u"t1"_s;
        tie.kind = AccessoryKind::Tie;
        tie.segmentId = u"seg3"_s;
        tie.partNumber = u"TIE-1"_s;
        h.accessories.push_back(tie);
        Bom bom = buildBom(h, bomLibrary());
        QCOMPARE(bom.sleeving.size(), size_t(1));
        QCOMPARE(bom.sleeving[0].sleevingId, u"pet-6"_s);
        QCOMPARE(bom.sleeving[0].lengthMm, 750.0); // seg1 300 + seg2 450
        // A tie the user placed on the factory loom always counts.
        QCOMPARE(findPart(bom, PartCategory::Tie, u"TIE-1"_s)->quantity, 1);

        // Sleeving added over the factory loom by this build: seg3's 120 mm shrink counts,
        // 120 * 1.05 = 126 with waste.
        h.layoutSegments[2].addOnSleeving = true;
        bom = buildBom(h, bomLibrary());
        QCOMPARE(bom.sleeving.size(), size_t(2));
        QCOMPARE(bom.sleeving[1].sleevingId, u"hs"_s);
        QCOMPARE(bom.sleeving[1].lengthMm, 120.0);
        QCOMPARE(bom.sleeving[1].lengthWithWasteMm, 126.0);
    }

    void labelsAndTies()
    {
        Harness h = bomSample();
        auto add = [&](const QString &id, AccessoryKind kind, const QString &segment, const QString &text,
                       const QString &partNumber, const QString &cover, double coverMm) {
            LayoutAccessory a;
            a.id = id;
            a.kind = kind;
            a.segmentId = segment;
            a.text = text;
            a.partNumber = partNumber;
            a.coverSleevingId = cover;
            a.coverLengthMm = coverMm;
            h.accessories.push_back(a);
        };
        add(u"a1"_s, AccessoryKind::Label, u"seg1"_s, u"ECU"_s, u"LBL-1"_s, u"hs"_s, 40);
        add(u"a2"_s, AccessoryKind::Label, u"seg2"_s, u"SENSOR"_s, u"LBL-1"_s, u"hs"_s, 40);
        add(u"a3"_s, AccessoryKind::Label, u"seg2"_s, u"LOGO"_s, u"LBL-2"_s, {}, 0); // no cover
        add(u"a4"_s, AccessoryKind::Tie, u"seg3"_s, {}, u"TIE-1"_s, u"pet-6"_s, 99); // ties have no cover
        const Bom bom = buildBom(h, bomLibrary());
        // Shrink "hs": seg3 120 + two covers 40 + 40 = 200 mm in 3 pieces; with waste 210.
        QCOMPARE(bom.sleeving[1].sleevingId, u"hs"_s);
        QCOMPARE(bom.sleeving[1].pieces, 3);
        QCOMPARE(bom.sleeving[1].lengthMm, 200.0);
        QCOMPARE(bom.sleeving[1].lengthWithWasteMm, 210.0);
        // PET is unchanged by the tie: 2 pieces, 750 mm.
        QCOMPARE(bom.sleeving[0].pieces, 2);
        QCOMPARE(bom.sleeving[0].lengthMm, 750.0);
        QCOMPARE(findPart(bom, PartCategory::Label, u"LBL-1"_s)->quantity, 2);
        QCOMPARE(findPart(bom, PartCategory::Label, u"LBL-1"_s)->references, (QStringList{u"ECU"_s, u"SENSOR"_s}));
        QCOMPARE(findPart(bom, PartCategory::Label, u"LBL-2"_s)->quantity, 1);
        QCOMPARE(findPart(bom, PartCategory::Tie, u"TIE-1"_s)->quantity, 1);
        // Labels and ties come after the other parts.
        QCOMPARE(bom.parts.back().category, PartCategory::Tie);

        // A backshell and its strain relief tie on the ECU; the tie joins the layout ties.
        h.connectors[0].backshellPartNumber = u"BS-1"_s;
        h.connectors[0].strainReliefPartNumber = u"TIE-1"_s;
        const Bom withBackshell = buildBom(h, bomLibrary());
        QCOMPARE(findPart(withBackshell, PartCategory::Backshell, u"BS-1"_s)->quantity, 1);
        QCOMPARE(findPart(withBackshell, PartCategory::Backshell, u"BS-1"_s)->references, QStringList{u"ECU"_s});
        QCOMPARE(findPart(withBackshell, PartCategory::Tie, u"TIE-1"_s)->quantity, 2);
        // Backshells right after the connectors.
        QCOMPARE(withBackshell.parts[2].category, PartCategory::Backshell);
    }

    // A bought cable: its conductors leave the wire lines (still in the cut list) and the
    // cable is one piece, the run its conductors share.
    void boughtCable()
    {
        Harness h = bomSample();
        Cable cb = cable(u"cb"_s, u"CAN"_s, {u"w1"_s, u"w2"_s});
        cb.source = CableSource::Bought;
        cb.partNumber = u"CBL-2"_s;
        h.cables = {cb};
        const Bom bom = buildBom(h, bomLibrary());
        // RED/WHT was w1 + w2 only: gone. BLK keeps w3 + w4 + w5.
        QCOMPARE(bom.wires.size(), size_t(1));
        QCOMPARE(bom.wires[0].baseColor, u"BLK"_s);
        QCOMPARE(bom.cutList.size(), size_t(5));
        QCOMPARE(bom.cutList[0].cables, QStringList{u"CAN"_s});
        QVERIFY(!bom.cutList[0].shield);
        // w1 (seg1, seg2) and w2 (seg1, seg3) share seg1: 300 mm (a multiple of 5);
        // with 5 % waste 315.
        QCOMPARE(bom.cables.size(), size_t(1));
        const CableLine &line = bom.cables[0];
        QCOMPARE(line.kind, CableLine::Kind::Cable);
        QCOMPARE(line.partNumber, u"CBL-2"_s);
        QCOMPARE(line.references, QStringList{u"CAN"_s});
        QCOMPARE(line.pieces, 1);
        QCOMPARE(line.lengthMm, 300.0);
        QCOMPARE(line.lengthWithWasteMm, 315.0);
        QCOMPARE(line.piecesWithoutLength, 0);

        // Already in the factory harness: not counted.
        for (Wire &w : h.wires)
            w.factory = w.id == u"w1"_s || w.id == u"w2"_s;
        QVERIFY(buildBom(h, bomLibrary()).cables.empty());
    }

    // A built twisted pair with a shield: conductors are wire (with the twist take-up), the
    // shield wire is braid, measured along the pair's run.
    void builtShieldedPair()
    {
        Harness h = bomSample();
        Cable cb = cable(u"cb"_s, u"TP"_s, {u"w1"_s, u"w4"_s});
        cb.shieldWireId = u"w2"_s;
        h.cables = {cb};
        const Bom bom = buildBom(h, bomLibrary());
        // RED/WHT: w1 only (w2 is the shield). w1 cut 850 with the take-up (tst_wirelength).
        QCOMPARE(bom.wires[0].pieces, 1);
        QCOMPARE(bom.wires[0].lengthMm, 850.0);
        // BLK unchanged: w3 105 + w4 1000 (override, no take-up); w5 unrouted.
        QCOMPARE(bom.wires[1].lengthMm, 1105.0);
        // Braid: run of w1 and w4, 750 mm; with 5 % waste 787.5. No part number: flagged.
        QCOMPARE(bom.cables.size(), size_t(1));
        QCOMPARE(bom.cables[0].kind, CableLine::Kind::ShieldBraid);
        QCOMPARE(bom.cables[0].lengthMm, 750.0);
        QCOMPARE(bom.cables[0].lengthWithWasteMm, 787.5);
        QCOMPARE(bom.flaggedCount(), buildBom(bomSample(), bomLibrary()).flaggedCount() + 1);
        const auto shield = std::find_if(bom.cutList.begin(), bom.cutList.end(),
                                         [](const CutLine &c) { return c.wireId == u"w2"_s; });
        QVERIFY(shield->shield);
        // Without a shield a built cable is only wire.
        h.cables[0].shieldWireId.clear();
        QVERIFY(buildBom(h, bomLibrary()).cables.empty());
    }

    void flagged()
    {
        // BLK group without length, connector and terminal lines without P/N, unknown sleeving.
        QCOMPARE(buildBom(bomSample(), bomLibrary()).flaggedCount(), 4);
    }

    void csvWires()
    {
        const Bom bom = buildBom(bomSample(), bomLibrary());
        QCOMPARE(sectionToCsv(bom, CsvSection::Wires, Units::Millimeters),
                 u"Color,Stripe,Gauge,Wire type,Pieces,Length (mm),Length with waste (mm),Pieces without length\r\n"
                 "RED,WHT,18 AWG,,2,1270,1333.5,0\r\n"
                 "BLK,,20 AWG,,3,1105,1160.3,1\r\n"_s); // mm to 0.1
        // 1270 mm = 50 in; 1333.5 mm = 52.5 in.
        QVERIFY(sectionToCsv(bom, CsvSection::Wires, Units::Inches).contains(u"RED,WHT,18 AWG,,2,50,52.5,0"_s));
    }

    void csvQuotingAndSections()
    {
        const Bom bom = buildBom(bomSample(), bomLibrary());
        const QString cut = sectionToCsv(bom, CsvSection::CutList, Units::Millimeters);
        QVERIFY(cut.contains(u"\"5V, \"\"REF\"\"\",ECU : 1,SENSOR : 1,RED,WHT,18 AWG,,,810,\r\n"_s));
        QVERIFY(cut.contains(u",,not routed\r\n"_s));
        QVERIFY(sectionToCsv(bom, CsvSection::Extras, Units::Millimeters)
                    .contains(u"TAPE,\"Cloth tape, 19 mm\",2,roll,\r\n"_s));
        QVERIFY(sectionToCsv(bom, CsvSection::Parts, Units::Millimeters)
                    .contains(u"Terminal,(no part number),,2,ECU : 4; LAMP : 1\r\n"_s));
        const QString all = bomToCsv(bom, Units::Millimeters);
        QVERIFY(all.startsWith(u"Wire\r\n"_s));
        QVERIFY(all.contains(u"\r\n\r\nCut list\r\n"_s));
        QVERIFY(all.contains(u"\r\n\r\nOther items\r\n"_s));
        QVERIFY(all.contains(u"\r\n\r\nCables\r\n"_s));
    }

    void csvCables()
    {
        Harness h = bomSample();
        Cable cb = cable(u"cb"_s, u"TP"_s, {u"w1"_s, u"w4"_s});
        cb.shieldWireId = u"w2"_s;
        h.cables = {cb};
        const Bom bom = buildBom(h, bomLibrary());
        // Braid 750 mm, 787.5 with waste (builtShieldedPair).
        QCOMPARE(sectionToCsv(bom, CsvSection::Cables, Units::Millimeters),
                 u"Kind,Part number,Pieces,Length (mm),Length with waste (mm),Pieces without length,Used at\r\n"
                 "Shield braid,(no part number),1,750,787.5,0,TP\r\n"_s);
        const QString cut = sectionToCsv(bom, CsvSection::CutList, Units::Millimeters);
        QVERIFY(cut.contains(u",TP,850,"_s));        // w1, with the twist take-up
        QVERIFY(cut.contains(u",TP shield,460,"_s)); // w2
    }

    void onePiecePlugIsCountedOnce()
    {
        // A one-piece power plug (its part number as its pin's terminal) is one part, counted
        // as the connector; a stud with no lug chosen yet stays an open terminal line.
        Harness h;
        Connector plug;
        plug.id = u"p"_s;
        plug.label = u"BH1-P"_s;
        plug.partNumber = u"RL00571-25"_s;
        plug.pins.push_back(Pin{u"p1"_s, u"1"_s, {}, {}, {}, false, {}, {}, {}});
        plug.pins[0].terminalPartNumber = u"RL00571-25"_s;
        Connector feedThru;
        feedThru.id = u"j"_s;
        feedThru.label = u"BH1-J"_s;
        feedThru.partNumber = u"RL9057-101-F1"_s;
        feedThru.pins.push_back(Pin{u"j1"_s, u"1"_s, {}, {}, {}, false, {}, {}, {}});
        h.connectors = {plug, feedThru};
        Wire a, b;
        a.id = u"a"_s;
        a.endA = PinRef{u"p"_s, u"p1"_s};
        a.endB = PinRef{u"j"_s, u"j1"_s};
        h.wires = {a};
        const Bom bom = buildBom(h, Library{});
        const PartLine *connector = findPart(bom, PartCategory::Connector, u"RL00571-25"_s);
        QVERIFY(connector && connector->quantity == 1);
        QVERIFY(!findPart(bom, PartCategory::Terminal, u"RL00571-25"_s));
        const PartLine *lug = findPart(bom, PartCategory::Terminal, QString());
        QVERIFY(lug && lug->quantity == 1 && lug->references == QStringList{u"BH1-J : 1"_s});
    }

    void emptyHarness()
    {
        const Bom bom = buildBom(Harness{}, Library{});
        QVERIFY(bom.wires.empty() && bom.parts.empty() && bom.sleeving.empty());
        QCOMPARE(bom.flaggedCount(), 0);
    }
};

QTEST_GUILESS_MAIN(TestBom)
#include "tst_bom.moc"
