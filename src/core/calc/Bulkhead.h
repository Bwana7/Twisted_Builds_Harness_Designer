// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Planning a bulkhead: the mated connector pair that carries a harness's wires through a
// body panel, splitting it into two modules. The plan picks housings and contacts from the
// parts library by each wire's size and design current; EditOps::insertBulkhead applies it.

#include "model/Harness.h"

#include <QStringList>

#include <vector>

namespace tbh::calc {

// A wire whose route runs through a layout segment.
struct CrossingWire
{
    QString wireId;
    bool endAOnNodeASide = true; // its end A lies on the segment's node A side
};

// Wires routed through the segment, in model order (unrouted wires are left out).
std::vector<CrossingWire> wiresThroughSegment(const Harness &harness, const QString &segmentId);

struct BulkheadOptions
{
    // Families (ConnectorPart::family) to choose from; empty = every family.
    QStringList families;
    // The receptacle (pin) half must mount through the panel (ConnectorPart::panelMount).
    bool panelMountReceptacle = true;
    int spares = 1; // empty cavities each housing keeps at least (one-pole housings: none)
};

struct BulkheadCavity
{
    QString wireId;
    QString cavity;         // label, the same in both halves (pins mate by label)
    QString pinTerminal;    // receptacle side terminal part number
    QString socketTerminal; // plug side terminal part number
};

struct BulkheadHousing
{
    ConnectorPart receptacle; // male: pins
    ConnectorPart plug;       // female: sockets
    std::vector<BulkheadCavity> cavities; // in the receptacle's cavity order
};

struct BulkheadPlan
{
    std::vector<BulkheadHousing> housings;
    // Why a wire fits no housing. The plan cannot be applied while there are any.
    QStringList problems;
    // Things to know, e.g. wires sized by their gauge alone (no design current).
    QStringList notes;
    bool usable() const { return problems.isEmpty() && !housings.empty(); }
};

// Housings and contacts for `wireIds`:
// - candidates are receptacles (male housings) with a contact size and a mating plug (female,
//   same cavity count) in the library, in an allowed family; with panelMountReceptacle,
//   only panel-mount receptacles;
// - a wire fits a candidate when a terminal of each half takes its gauge (library wire range,
//   by cross-section) and, when the wire has a design current, is rated for at least that
//   (a terminal without a rating does not carry a known current); a stud half
//   (ConnectorPart::studThread, a power feed-thru) takes any wire on a ring lug, chosen per
//   wire (a note says so), so the other half's contact decides;
// - one housing takes every wire when one fits them all with `spares` cavities left empty
//   (a one-pole housing keeps none):
//   the fewest cavities, then the family with the lowest-rated contacts. Otherwise the
//   lowest-rated family the first remaining wire fits takes as many remaining wires as its
//   largest housing holds (in the smallest of its housings that holds them), and the rest
//   are planned the same way, so a last few wires get the smallest housing of any family;
// - in each housing the conductors of a twisted or shielded cable take consecutive cavities
//   (shield after its conductors), then the other wires, in model order.
BulkheadPlan planBulkhead(const Harness &harness, const Library &library, const std::vector<QString> &wireIds,
                          const BulkheadOptions &options);

} // namespace tbh::calc
