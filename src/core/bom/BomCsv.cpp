// SPDX-License-Identifier: GPL-3.0-or-later
#include "bom/BomCsv.h"

#include <QCoreApplication>
#include <QLocale>

namespace tbh::bom {

namespace {
// Translation context for this file (picked up by lupdate).
class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::bom::BomCsv)
};
} // namespace

namespace {

QString field(const QString &value)
{
    if (value.contains(QLatin1Char(',')) || value.contains(QLatin1Char('"')) || value.contains(QLatin1Char('\n'))
        || value.contains(QLatin1Char('\r'))) {
        QString escaped = value;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QLatin1Char('"') + escaped + QLatin1Char('"');
    }
    return value;
}

QString row(const QStringList &fields)
{
    QStringList escaped;
    for (const QString &f : fields)
        escaped.append(field(f));
    return escaped.join(QLatin1Char(',')) + QStringLiteral("\r\n");
}

QString number(double value, int decimals)
{
    QString text = QLocale::c().toString(value, 'f', decimals);
    if (text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0')))
            text.chop(1);
        if (text.endsWith(QLatin1Char('.')))
            text.chop(1);
    }
    return text;
}

QString length(double mm, Units units)
{
    return number(mmToUnits(mm, units), units == Units::Inches ? 2 : 1);
}

QString gauge(const Gauge &g)
{
    return number(g.value, 3) + (g.system == GaugeSystem::Awg ? QStringLiteral(" AWG") : QStringLiteral(" mm2"));
}

QString partNumberOrNone(const QString &pn)
{
    return pn.isEmpty() ? Tr::tr("(no part number)") : pn;
}

QString categoryName(PartCategory c)
{
    switch (c) {
    case PartCategory::Connector:
        return Tr::tr("Connector");
    case PartCategory::Backshell:
        return Tr::tr("Backshell");
    case PartCategory::Terminal:
        return Tr::tr("Terminal");
    case PartCategory::Seal:
        return Tr::tr("Seal");
    case PartCategory::CavityPlug:
        return Tr::tr("Cavity plug");
    case PartCategory::Splice:
        return Tr::tr("Splice");
    case PartCategory::Label:
        return Tr::tr("Label");
    case PartCategory::Tie:
        return Tr::tr("Tie / strain relief");
    case PartCategory::Mount:
        return Tr::tr("Mount (clip, clamp)");
    }
    return {};
}

QString sectionTitle(CsvSection section)
{
    switch (section) {
    case CsvSection::Wires:
        return Tr::tr("Wire");
    case CsvSection::CutList:
        return Tr::tr("Cut list");
    case CsvSection::Cables:
        return Tr::tr("Cables");
    case CsvSection::Sleeving:
        return Tr::tr("Sleeving");
    case CsvSection::Parts:
        return Tr::tr("Parts");
    case CsvSection::Extras:
        return Tr::tr("Other items");
    }
    return {};
}

} // namespace

QString cableKindName(CableLine::Kind kind)
{
    return kind == CableLine::Kind::Cable ? Tr::tr("Cable") : Tr::tr("Shield braid");
}

QString cutLineCableText(const CutLine &line)
{
    if (line.shield && !line.cables.isEmpty())
        return Tr::tr("%1 shield").arg(line.cables.front());
    return line.cables.join(QStringLiteral(", "));
}

QString sectionFileName(CsvSection section)
{
    switch (section) {
    case CsvSection::Wires:
        return QStringLiteral("wires");
    case CsvSection::CutList:
        return QStringLiteral("cut-list");
    case CsvSection::Cables:
        return QStringLiteral("cables");
    case CsvSection::Sleeving:
        return QStringLiteral("sleeving");
    case CsvSection::Parts:
        return QStringLiteral("parts");
    case CsvSection::Extras:
        return QStringLiteral("other-items");
    }
    return {};
}

QString sectionToCsv(const Bom &bom, CsvSection section, Units units)
{
    const QString u = unitsSymbol(units);
    QString csv;
    switch (section) {
    case CsvSection::Wires:
        csv += row({Tr::tr("Color"), Tr::tr("Stripe"), Tr::tr("Gauge"), Tr::tr("Wire type"), Tr::tr("Pieces"),
                    Tr::tr("Length (%1)").arg(u), Tr::tr("Length with waste (%1)").arg(u), Tr::tr("Pieces without length")});
        for (const WireLine &w : bom.wires)
            csv += row({w.baseColor, w.stripeColor, gauge(w.gauge), w.wireTypeName.isEmpty() ? w.wireTypeId : w.wireTypeName,
                        QString::number(w.pieces), length(w.lengthMm, units), length(w.lengthWithWasteMm, units),
                        QString::number(w.piecesWithoutLength)});
        break;
    case CsvSection::CutList:
        csv += row({Tr::tr("Circuit ID"), Tr::tr("Wire"), Tr::tr("End A"), Tr::tr("End B"), Tr::tr("Color"), Tr::tr("Stripe"), Tr::tr("Gauge"), Tr::tr("Wire type"),
                    Tr::tr("Cable"), Tr::tr("Cut length (%1)").arg(u), Tr::tr("Note")});
        for (const CutLine &c : bom.cutList)
            csv += row({c.circuitId, c.name, c.endA, c.endB, c.baseColor, c.stripeColor, gauge(c.gauge), c.wireTypeName,
                        cutLineCableText(c), c.cutMm ? length(*c.cutMm, units) : QString(),
                        !c.cutMm ? Tr::tr("not routed") : (c.overridden ? Tr::tr("manual length") : QString())});
        break;
    case CsvSection::Cables:
        csv += row({Tr::tr("Kind"), Tr::tr("Part number"), Tr::tr("Pieces"), Tr::tr("Length (%1)").arg(u),
                    Tr::tr("Length with waste (%1)").arg(u), Tr::tr("Pieces without length"), Tr::tr("Used at")});
        for (const CableLine &c : bom.cables)
            csv += row({cableKindName(c.kind), partNumberOrNone(c.partNumber), QString::number(c.pieces),
                        length(c.lengthMm, units), length(c.lengthWithWasteMm, units),
                        QString::number(c.piecesWithoutLength), c.references.join(QStringLiteral("; "))});
        break;
    case CsvSection::Sleeving:
        csv += row({Tr::tr("Type"), Tr::tr("Size"), Tr::tr("Pieces"), Tr::tr("Length (%1)").arg(u),
                    Tr::tr("Length with waste (%1)").arg(u)});
        for (const SleevingLine &s : bom.sleeving)
            csv += row({s.family, s.known ? s.sizeLabel : Tr::tr("(not in library)"), QString::number(s.pieces),
                        length(s.lengthMm, units), length(s.lengthWithWasteMm, units)});
        break;
    case CsvSection::Parts:
        csv += row({Tr::tr("Category"), Tr::tr("Part number"), Tr::tr("Description"), Tr::tr("Quantity"), Tr::tr("Used at")});
        for (const PartLine &p : bom.parts)
            csv += row({categoryName(p.category), partNumberOrNone(p.partNumber), p.description,
                        QString::number(p.quantity), p.references.join(QStringLiteral("; "))});
        break;
    case CsvSection::Extras:
        csv += row({Tr::tr("Part number"), Tr::tr("Description"), Tr::tr("Quantity"), Tr::tr("Unit"), Tr::tr("Notes")});
        for (const BomExtra &e : bom.extras)
            csv += row({e.partNumber, e.description, number(e.quantity, 3), e.unit, e.notes});
        break;
    }
    return csv;
}

QString bomToCsv(const Bom &bom, Units units)
{
    QString csv;
    for (CsvSection section : kCsvSections) {
        if (!csv.isEmpty())
            csv += QStringLiteral("\r\n");
        csv += row({sectionTitle(section)});
        csv += sectionToCsv(bom, section, units);
    }
    return csv;
}

} // namespace tbh::bom
