// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/Library.h"

#include <QSet>

namespace tbh {

std::optional<double> WireType::outerDiameterMm(const Gauge &gauge) const
{
    for (const WireOuterDiameter &od : outerDiameters) {
        if (od.gauge == gauge)
            return od.odMm;
    }
    return std::nullopt;
}

const WireType *Library::wireType(const QString &id) const
{
    for (const WireType &t : wireTypes) {
        if (t.id == id)
            return &t;
    }
    return nullptr;
}

const Sleeving *Library::sleeving(const QString &id) const
{
    for (const Sleeving &s : sleevings) {
        if (s.id == id)
            return &s;
    }
    return nullptr;
}

const QStringList &ConnectorPart::parts(PinPartKind kind) const
{
    switch (kind) {
    case PinPartKind::Seal:
        return seals;
    case PinPartKind::Plug:
        return plugs;
    case PinPartKind::Terminal:
        break;
    }
    return terminals;
}

const ComponentPart *Library::componentPart(const QString &partNumber) const
{
    if (partNumber.trimmed().isEmpty())
        return nullptr;
    for (const ComponentPart &p : componentParts) {
        if (p.partNumber == partNumber.trimmed())
            return &p;
    }
    return nullptr;
}

const ConnectorPart *Library::connectorPart(const QString &partNumber) const
{
    if (partNumber.trimmed().isEmpty())
        return nullptr;
    for (const ConnectorPart &p : connectorParts) {
        if (p.partNumber == partNumber.trimmed())
            return &p;
    }
    return nullptr;
}

const PinPart *Library::pinPart(PinPartKind kind, const QString &partNumber) const
{
    if (partNumber.trimmed().isEmpty())
        return nullptr;
    for (const PinPart &p : pinParts) {
        if (p.kind == kind && p.partNumber == partNumber.trimmed())
            return &p;
    }
    return nullptr;
}

QStringList Library::sleevingFamilies() const
{
    QStringList families;
    for (const Sleeving &s : sleevings) {
        if (!families.contains(s.family))
            families.append(s.family);
    }
    return families;
}

Library mergeLibraries(const Library &user, const Library &embedded)
{
    Library merged = user;
    for (const WireType &t : embedded.wireTypes) {
        if (!user.wireType(t.id))
            merged.wireTypes.push_back(t);
    }
    for (const Sleeving &s : embedded.sleevings) {
        if (!user.sleeving(s.id))
            merged.sleevings.push_back(s);
    }
    for (const ConnectorPart &p : embedded.connectorParts) {
        if (!user.connectorPart(p.partNumber))
            merged.connectorParts.push_back(p);
    }
    for (const PinPart &p : embedded.pinParts) {
        if (!user.pinPart(p.kind, p.partNumber))
            merged.pinParts.push_back(p);
    }
    for (const ComponentPart &p : embedded.componentParts) {
        if (!user.componentPart(p.partNumber))
            merged.componentParts.push_back(p);
    }
    return merged;
}

std::vector<PartChoice> pinPartChoices(const Library &library, const QString &housingPartNumber,
                                       PinPartKind kind)
{
    std::vector<PartChoice> choices;
    QSet<QString> listed;
    if (const ConnectorPart *housing = library.connectorPart(housingPartNumber)) {
        for (const QString &number : housing->parts(kind)) {
            if (listed.contains(number))
                continue;
            listed.insert(number);
            choices.push_back({number, library.pinPart(kind, number), true});
        }
    }
    for (const PinPart &p : library.pinParts) {
        if (p.kind == kind && !listed.contains(p.partNumber))
            choices.push_back({p.partNumber, &p, false});
    }
    return choices;
}

Library usedLibraryEntries(const Harness &harness, const Library &library)
{
    QSet<QString> wireTypes;
    for (const Wire &w : harness.wires)
        wireTypes.insert(w.wireTypeId);
    QSet<QString> sleevings;
    for (const LayoutSegment &s : harness.layoutSegments)
        sleevings.insert(s.sleevingId);
    for (const LayoutAccessory &a : harness.accessories)
        sleevings.insert(a.coverSleevingId);
    QSet<QString> connectors;
    QSet<QString> terminals, seals, plugs;
    for (const Connector &c : harness.connectors) {
        connectors.insert(c.partNumber.trimmed());
        for (const Pin &p : c.pins) {
            terminals.insert(p.terminalPartNumber.trimmed());
            seals.insert(p.sealPartNumber.trimmed());
            plugs.insert(p.plugPartNumber.trimmed());
        }
    }
    for (const FreeEnd &f : harness.freeEnds)
        terminals.insert(f.terminalPartNumber.trimmed());
    Library used;
    for (const ConnectorPart &p : library.connectorParts) {
        if (connectors.contains(p.partNumber))
            used.connectorParts.push_back(p);
    }
    for (const PinPart &p : library.pinParts) {
        const QSet<QString> &numbers = p.kind == PinPartKind::Terminal ? terminals
                                       : p.kind == PinPartKind::Seal   ? seals
                                                                       : plugs;
        if (numbers.contains(p.partNumber))
            used.pinParts.push_back(p);
    }
    for (const WireType &t : library.wireTypes) {
        if (wireTypes.contains(t.id))
            used.wireTypes.push_back(t);
    }
    for (const Sleeving &s : library.sleevings) {
        if (sleevings.contains(s.id))
            used.sleevings.push_back(s);
    }
    return used;
}

} // namespace tbh
