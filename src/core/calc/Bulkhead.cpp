// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc/Bulkhead.h"

#include "calc/PartFit.h"
#include "calc/WireLength.h"
#include "model/Queries.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <limits>

namespace tbh::calc {

using namespace Qt::StringLiterals;

namespace {

class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::calc::Bulkhead)
};

struct Candidate
{
    const ConnectorPart *receptacle = nullptr;
    const ConnectorPart *plug = nullptr;
    qsizetype cavities() const { return receptacle->cavityLabels.size(); }
};

// Housings of one family and contact size, fewest cavities first.
struct Family
{
    QString name;
    QString contactSize;
    double rating = std::numeric_limits<double>::max(); // lowest terminal rating: the order
    std::vector<Candidate> housings;
};

// First terminal of `numbers` that takes the wire's gauge and, when it has a design
// current, is rated for it.
const PinPart *fittingTerminal(const Library &library, const QStringList &numbers, const Wire &wire)
{
    for (const QString &number : numbers) {
        const PinPart *t = library.pinPart(PinPartKind::Terminal, number);
        if (!t || wireSizeFit(*t, wire.gauge) != Fit::Fits)
            continue;
        if (wire.currentA && (!t->ratedCurrentA || *t->ratedCurrentA < *wire.currentA))
            continue;
        return t;
    }
    return nullptr;
}

// A stud half (ConnectorPart::studThread) takes any wire on a ring lug; the other half's
// contact sets the size and current. At least one half has a contact.
bool halfFits(const Library &library, const ConnectorPart &half, const Wire &wire)
{
    return !half.studThread.isEmpty() || fittingTerminal(library, half.terminals, wire);
}

bool fits(const Library &library, const Candidate &c, const Wire &wire)
{
    if (!c.receptacle->studThread.isEmpty() && !c.plug->studThread.isEmpty())
        return false;
    return halfFits(library, *c.receptacle, wire) && halfFits(library, *c.plug, wire);
}

std::vector<Family> candidateFamilies(const Library &library, const BulkheadOptions &options)
{
    std::vector<Family> families;
    for (const ConnectorPart &r : library.connectorParts) {
        if (r.gender != Gender::Male || r.contactSize.isEmpty() || r.matingPart.isEmpty())
            continue;
        if (options.panelMountReceptacle && !r.panelMount)
            continue;
        if (!options.families.isEmpty() && !options.families.contains(r.family))
            continue;
        const ConnectorPart *plug = library.connectorPart(r.matingPart);
        if (!plug || plug->gender != Gender::Female || plug->cavityLabels.size() != r.cavityLabels.size())
            continue;
        auto it = std::find_if(families.begin(), families.end(), [&](const Family &f) {
            return f.name == r.family && f.contactSize == r.contactSize;
        });
        if (it == families.end()) {
            families.push_back({r.family, r.contactSize, std::numeric_limits<double>::max(), {}});
            it = families.end() - 1;
        }
        it->housings.push_back({&r, plug});
        for (const QString &number : r.terminals + plug->terminals) {
            if (const PinPart *t = library.pinPart(PinPartKind::Terminal, number); t && t->ratedCurrentA)
                it->rating = std::min(it->rating, *t->ratedCurrentA);
        }
    }
    for (Family &f : families) {
        std::stable_sort(f.housings.begin(), f.housings.end(),
                         [](const Candidate &a, const Candidate &b) { return a.cavities() < b.cavities(); });
    }
    std::stable_sort(families.begin(), families.end(), [](const Family &a, const Family &b) {
        return a.rating < b.rating;
    });
    return families;
}

// The wires in cavity order: each cable's conductors then its shield, cable by cable in
// model order, then the other wires in model order.
std::vector<const Wire *> orderedWires(const Harness &harness, const std::vector<QString> &wireIds)
{
    const QSet<QString> wanted(wireIds.begin(), wireIds.end());
    QHash<QString, const Wire *> byId;
    for (const Wire &w : harness.wires) {
        if (wanted.contains(w.id))
            byId.insert(w.id, &w);
    }
    std::vector<const Wire *> out;
    QSet<QString> taken;
    auto take = [&](const QString &id) {
        if (const Wire *w = byId.value(id); w && !taken.contains(id)) {
            taken.insert(id);
            out.push_back(w);
        }
    };
    for (const Cable &c : harness.cables) {
        for (const QString &id : c.wireIds)
            take(id);
        if (c.shielded())
            take(c.shieldWireId);
    }
    for (const Wire &w : harness.wires)
        take(w.id);
    return out;
}

QString wireText(const Harness &harness, const Wire &w)
{
    QString text = Tr::tr("%1 (%2").arg(describeWire(harness, w), gaugeText(w.gauge));
    if (w.currentA)
        text += Tr::tr(", %1 A").arg(QLocale().toString(*w.currentA, 'g', 4));
    return text + u')';
}

BulkheadHousing buildHousing(const Library &library, const Candidate &c, const std::vector<const Wire *> &wires)
{
    BulkheadHousing housing{*c.receptacle, *c.plug, {}};
    for (size_t i = 0; i < wires.size(); ++i) {
        // A stud half gets no contact: the ring lug is chosen per wire.
        const PinPart *pin = c.receptacle->studThread.isEmpty()
                                 ? fittingTerminal(library, c.receptacle->terminals, *wires[i]) : nullptr;
        const PinPart *socket = c.plug->studThread.isEmpty()
                                    ? fittingTerminal(library, c.plug->terminals, *wires[i]) : nullptr;
        housing.cavities.push_back({wires[i]->id, c.receptacle->cavityLabels[qsizetype(i)],
                                    pin ? pin->partNumber : QString(), socket ? socket->partNumber : QString()});
    }
    return housing;
}

} // namespace

std::vector<CrossingWire> wiresThroughSegment(const Harness &harness, const QString &segmentId)
{
    std::vector<CrossingWire> out;
    const LayoutGraph graph(harness);
    const auto [nodeA, nodeB] = graph.segmentNodes(segmentId);
    if (nodeA.isEmpty())
        return out;
    for (const Wire &w : harness.wires) {
        const Route route = graph.route(w);
        if (route.status != RouteStatus::Ok)
            continue;
        QString node = graph.nodeForEnd(w, false);
        for (const QString &s : route.segmentIds) {
            const auto [a, b] = graph.segmentNodes(s);
            if (s == segmentId) {
                out.push_back({w.id, node == nodeA});
                break;
            }
            node = node == a ? b : a;
        }
    }
    return out;
}

BulkheadPlan planBulkhead(const Harness &harness, const Library &library, const std::vector<QString> &wireIds,
                          const BulkheadOptions &options)
{
    BulkheadPlan plan;
    const std::vector<const Wire *> wires = orderedWires(harness, wireIds);
    if (wires.empty()) {
        plan.problems << Tr::tr("No wires run through this segment.");
        return plan;
    }
    const std::vector<Family> families = candidateFamilies(library, options);
    if (families.empty()) {
        plan.problems << (options.panelMountReceptacle
                              ? Tr::tr("The parts library has no panel-mount receptacle with a contact size and a "
                                       "mating plug in the chosen families.")
                              : Tr::tr("The parts library has no receptacle with a contact size and a mating plug in "
                                       "the chosen families."));
        return plan;
    }
    const int spares = std::max(0, options.spares);
    QStringList unsized;
    for (const Wire *w : wires) {
        if (!w->currentA)
            unsized << describeWire(harness, *w);
    }
    if (!unsized.isEmpty()) {
        const qsizetype more = unsized.size() - 3;
        plan.notes << (more > 0 ? Tr::tr("Sized by wire gauge alone, no design current: %1 and %n more.", nullptr, int(more))
                                      .arg(unsized.mid(0, 3).join(u", "_s))
                                : Tr::tr("Sized by wire gauge alone, no design current: %1.").arg(unsized.join(u", "_s)));
    }

    // The smallest housing (fewest cavities, then the lowest-rated family) that takes all of
    // `group` with the spares, or null.
    // A one-pole housing (a power feed-thru) keeps no spare: a spare there is another part.
    auto keepIn = [&](const Candidate &c) -> qsizetype { return c.cavities() == 1 ? 0 : spares; };
    auto smallestFor = [&](const std::vector<const Wire *> &group) -> const Candidate * {
        const Candidate *best = nullptr;
        for (const Family &f : families) {
            for (const Candidate &c : f.housings) {
                if (c.cavities() < qsizetype(group.size()) + keepIn(c) || (best && c.cavities() >= best->cavities()))
                    continue;
                if (std::all_of(group.begin(), group.end(), [&](const Wire *w) { return fits(library, c, *w); })) {
                    best = &c;
                    break; // the family's next housings are larger
                }
            }
        }
        return best;
    };

    // Wires no allowed housing takes at all.
    std::vector<const Wire *> rest;
    for (const Wire *w : wires) {
        const bool any = std::any_of(families.begin(), families.end(), [&](const Family &f) {
            return std::any_of(f.housings.begin(), f.housings.end(),
                               [&](const Candidate &c) { return fits(library, c, *w); });
        });
        if (any)
            rest.push_back(w);
        else
            plan.problems << Tr::tr("%1: no allowed housing has contacts that take this wire size%2.")
                                 .arg(wireText(harness, *w), w->currentA ? Tr::tr(" at this current") : QString());
    }
    while (!rest.empty()) {
        // All that is left in one housing, when one takes it.
        if (const Candidate *c = smallestFor(rest)) {
            plan.housings.push_back(buildHousing(library, *c, rest));
            break;
        }
        // Otherwise the lowest-rated family the first wire fits takes as many as fit it.
        const Family *family = nullptr;
        for (const Family &f : families) {
            if (std::any_of(f.housings.begin(), f.housings.end(),
                            [&](const Candidate &c) { return fits(library, c, *rest.front()); })) {
                family = &f;
                break;
            }
        }
        const Candidate *largest = nullptr;
        for (const Candidate &c : family->housings) {
            if (fits(library, c, *rest.front()))
                largest = &c;
        }
        const qsizetype keep = keepIn(*largest);
        if (largest->cavities() <= keep) {
            plan.problems << Tr::tr("%1: no %2 housing takes it with %n spare cavity(ies).", nullptr, spares)
                                 .arg(wireText(harness, *rest.front()), family->name);
            rest.erase(rest.begin());
            continue;
        }
        std::vector<const Wire *> chunk, left;
        for (const Wire *w : rest) {
            if (qsizetype(chunk.size()) < largest->cavities() - keep && fits(library, *largest, *w))
                chunk.push_back(w);
            else
                left.push_back(w);
        }
        const Candidate *c = smallestFor(chunk);
        plan.housings.push_back(buildHousing(library, c ? *c : *largest, chunk));
        rest = std::move(left);
    }
    if (plan.housings.size() > 1)
        plan.notes << Tr::tr("No single housing takes every wire: %n mated pairs side by side.", nullptr,
                             int(plan.housings.size()));
    for (const BulkheadHousing &h : plan.housings) {
        for (const ConnectorPart *half : {&h.receptacle, &h.plug}) {
            if (half->studThread.isEmpty())
                continue;
            for (const BulkheadCavity &cv : h.cavities) {
                const auto w = std::find_if(wires.begin(), wires.end(), [&](const Wire *x) { return x->id == cv.wireId; });
                plan.notes << Tr::tr("%1 ends on the %2 stud of %3 with a ring lug: choose one for %4.")
                                  .arg(wireText(harness, **w), half->studThread, half->partNumber, gaugeText((*w)->gauge));
            }
        }
    }
    return plan;
}

} // namespace tbh::calc
