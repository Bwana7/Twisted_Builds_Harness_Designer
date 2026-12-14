// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Keeping modules and the schematic in step with the bulkheads. A bulkhead (a mated connector
// pair, Connector::mateId) splits a harness into sections: items that wires join, without
// going across a mated pair. Each section is one module: a harness built and installed as a
// unit. Each module gets a schematic sheet of its own (SchematicSheet::moduleId) showing its
// items and wires, with both halves of each of its bulkheads at the sheet's right edge.

#include "model/Harness.h"

#include <QStringList>

#include <vector>

namespace tbh {

// Connector, splice and free end ids grouped into the sections wires join them in, without
// crossing mated connectors; in model order (connectors, splices, free ends). Items no wire
// reaches are left out.
std::vector<std::vector<QString>> wiredSections(const Harness &harness);

// Whether a mated pair joins two different sections (so the harness is split into modules).
bool splitByBulkheads(const Harness &harness);

struct ModuleSync
{
    QStringList notes;     // what changed
    QStringList conflicts; // sections whose items name more than one module
};

// Brings `harness` in step, in place:
// - Modules (only when splitByBulkheads()): a section whose items name one module puts its
//   other items in it; a section naming none gets a new module, named after its busiest
//   connector ("ECU side"), or with no connector after its first named wire ("Ground strap");
//   a section naming several is left as it is and reported.
// - Sheets: each module with items gets a sheet (named for it); sheets of modules that are
//   gone or empty go. Items show on their module's sheet and bulkhead halves on both sides'
//   sheets; an item newly shown there keeps its place relative to the others from its own
//   sheet (sheets stacked top to bottom), and bulkhead halves line up at the right edge, its
//   own half inside. Wires of a module are drawn on its sheet too. Items keep their own
//   sheets, except in a harness with a single sheet of its own: module items move to their
//   module sheets, and that sheet goes once nothing is left on it.
// Running it again changes nothing, and keeps whatever was arranged on module sheets.
ModuleSync syncModulesAndSheets(Harness &harness);

} // namespace tbh
