// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/ModuleSheets.h"

#include "model/Queries.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <functional>
#include <limits>
#include <map>

namespace tbh {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("tbh::ModuleSheets", text);
}

// The module field of a connector, splice or free end.
QString *moduleField(Harness &h, const QString &id)
{
    for (Connector &c : h.connectors) {
        if (c.id == id)
            return &c.moduleId;
    }
    for (Splice &s : h.splices) {
        if (s.id == id)
            return &s.moduleId;
    }
    for (FreeEnd &f : h.freeEnds) {
        if (f.id == id)
            return &f.moduleId;
    }
    return nullptr;
}

std::vector<QString> itemIds(const Harness &h)
{
    std::vector<QString> out;
    for (const Connector &c : h.connectors)
        out.push_back(c.id);
    for (const Splice &s : h.splices)
        out.push_back(s.id);
    for (const FreeEnd &f : h.freeEnds)
        out.push_back(f.id);
    return out;
}

const Connector *connector(const Harness &h, const QString &id)
{
    for (const Connector &c : h.connectors) {
        if (c.id == id)
            return &c;
    }
    return nullptr;
}

struct Box
{
    double x0 = std::numeric_limits<double>::max(), y0 = std::numeric_limits<double>::max();
    double x1 = std::numeric_limits<double>::lowest(), y1 = std::numeric_limits<double>::lowest();
    bool empty() const { return x0 > x1; }
    void add(const QPointF &p)
    {
        x0 = std::min(x0, p.x());
        y0 = std::min(y0, p.y());
        x1 = std::max(x1, p.x());
        y1 = std::max(y1, p.y());
    }
};

constexpr double kSheetGap = 600;    // between own sheets stacked on a module sheet
constexpr double kEdgeGap = 500;     // from the rightmost item to the bulkhead column
constexpr double kMateGap = 350;     // between the two halves of a bulkhead
constexpr double kBulkheadStep = 300; // between bulkheads in the column

} // namespace

std::vector<std::vector<QString>> wiredSections(const Harness &harness)
{
    const std::vector<QString> ids = itemIds(harness);
    QHash<QString, QString> parent;
    for (const QString &id : ids)
        parent.insert(id, id);
    std::function<QString(const QString &)> find = [&](const QString &id) {
        QString root = id;
        while (parent.value(root) != root)
            root = parent.value(root);
        QString at = id;
        while (parent.value(at) != root) {
            const QString next = parent.value(at);
            parent[at] = root;
            at = next;
        }
        return root;
    };
    QSet<QString> wired;
    for (const Wire &w : harness.wires) {
        const QString a = wireEndItemId(w.endA), b = wireEndItemId(w.endB);
        if (!parent.contains(a) || !parent.contains(b))
            continue;
        wired.insert(a);
        wired.insert(b);
        const QString ra = find(a), rb = find(b);
        if (ra != rb)
            parent[rb] = ra;
    }
    std::vector<std::vector<QString>> sections;
    QHash<QString, size_t> sectionOf;
    for (const QString &id : ids) {
        if (!wired.contains(id))
            continue;
        const QString root = find(id);
        auto it = sectionOf.find(root);
        if (it == sectionOf.end()) {
            it = sectionOf.insert(root, sections.size());
            sections.emplace_back();
        }
        sections[*it].push_back(id);
    }
    return sections;
}

bool splitByBulkheads(const Harness &harness)
{
    QHash<QString, size_t> sectionOf;
    const auto sections = wiredSections(harness);
    for (size_t i = 0; i < sections.size(); ++i) {
        for (const QString &id : sections[i])
            sectionOf.insert(id, i);
    }
    for (const Connector &c : harness.connectors) {
        if (c.mateId.isEmpty() || !sectionOf.contains(c.id) || !sectionOf.contains(c.mateId))
            continue;
        if (sectionOf.value(c.id) != sectionOf.value(c.mateId))
            return true;
    }
    return false;
}

ModuleSync syncModulesAndSheets(Harness &h)
{
    ModuleSync out;

    // ---- modules from the sections the bulkheads cut (conflicts are reported either way)
    const bool split = splitByBulkheads(h);
    {
        QHash<QString, int> wiresOn;
        for (const Wire &w : h.wires) {
            ++wiresOn[wireEndItemId(w.endA)];
            ++wiresOn[wireEndItemId(w.endB)];
        }
        for (const std::vector<QString> &section : wiredSections(h)) {
            QSet<QString> named;
            for (const QString &id : section) {
                const QString *m = moduleField(h, id);
                if (m && !m->isEmpty() && findModule(h, *m))
                    named.insert(*m);
            }
            if (named.size() > 1) {
                QStringList names;
                for (const QString &m : named)
                    names << findModule(h, m)->name;
                names.sort();
                out.conflicts << tr("Wires join items of the modules %1: put a bulkhead between them or give them "
                                    "one module.")
                                     .arg(names.join(QStringLiteral(", ")));
                continue;
            }
            if (!split)
                continue;
            QString moduleId = named.isEmpty() ? QString() : *named.begin();
            if (moduleId.isEmpty()) {
                QString busiest;
                int most = -1;
                for (const QString &id : section) {
                    const Connector *c = connector(h, id);
                    if (c && wiresOn.value(id) > most) {
                        most = wiresOn.value(id);
                        busiest = c->label.isEmpty() ? tr("(unlabeled)") : c->label;
                    }
                }
                // No connector (e.g. a ground strap between two ring terminals): the wire's name.
                QString wireName;
                if (busiest.isEmpty()) {
                    const QSet<QString> inSection(section.begin(), section.end());
                    for (const Wire &w : h.wires) {
                        if (!w.name.isEmpty() && inSection.contains(wireEndItemId(w.endA))) {
                            wireName = w.name;
                            break;
                        }
                    }
                }
                QString base = !busiest.isEmpty() ? tr("%1 side").arg(busiest) : !wireName.isEmpty() ? wireName : tr("Module");
                QString name = base;
                for (int n = 2; std::any_of(h.modules.begin(), h.modules.end(),
                                            [&](const Module &m) { return m.name == name; });
                     ++n)
                    name = QStringLiteral("%1 %2").arg(base).arg(n);
                Module module;
                module.id = newId();
                module.name = name;
                h.modules.push_back(module);
                moduleId = module.id;
                out.notes << tr("New module %1.").arg(name);
            }
            for (const QString &id : section) {
                QString *m = moduleField(h, id);
                if (m && (m->isEmpty() || !findModule(h, *m)))
                    *m = moduleId;
            }
        }
    }

    // ---- sheets: one per module with items
    Schematic &sch = h.schematic;
    const std::vector<QString> items = itemIds(h);
    QHash<QString, QString> moduleOf; // item -> module (existing modules only)
    QSet<QString> used;
    for (const QString &id : items) {
        const QString *m = moduleField(h, id);
        if (m && !m->isEmpty() && findModule(h, *m)) {
            moduleOf.insert(id, *m);
            used.insert(*m);
        }
    }
    // Where everything is now, before the sheet list changes.
    std::map<QString, std::vector<std::pair<QString, QPointF>>> positions;
    for (const QString &id : items) {
        const SchematicPlacement *p = sch.placements.count(id) ? &sch.placements.at(id) : nullptr;
        positions[id] = p ? p->sheetPositions(sch.resolvedSheetId(p->sheetId))
                          : std::vector<std::pair<QString, QPointF>>{{sch.sheets.front().id, QPointF()}};
    }
    std::map<QString, std::vector<QString>> wireSheetsBefore; // drawn on, for wires with no sheet entry
    for (const Wire &w : h.wires)
        wireSheetsBefore[w.id] = wireSheets(h, w).sheets;

    QSet<QString> removed;
    std::vector<SchematicSheet> sheets;
    QHash<QString, QString> sheetOfModule;
    for (const SchematicSheet &s : sch.sheets) {
        if (!s.moduleId.isEmpty() && (!used.contains(s.moduleId) || sheetOfModule.contains(s.moduleId))) {
            removed.insert(s.id);
            out.notes << tr("Removed the sheet %1 (its module has no items).").arg(s.name);
            continue;
        }
        SchematicSheet kept = s;
        if (!s.moduleId.isEmpty()) {
            sheetOfModule.insert(s.moduleId, s.id);
            kept.name = findModule(h, s.moduleId)->name; // follows the module's name
        }
        sheets.push_back(kept);
    }
    for (const Module &m : h.modules) {
        if (!used.contains(m.id) || sheetOfModule.contains(m.id))
            continue;
        SchematicSheet sheet;
        sheet.id = newId();
        sheet.name = m.name;
        sheet.moduleId = m.id;
        sheets.push_back(sheet);
        sheetOfModule.insert(m.id, sheet.id);
        out.notes << tr("New sheet for the module %1.").arg(m.name);
    }
    QSet<QString> moduleSheets;
    std::vector<QString> ownSheets;
    for (const SchematicSheet &s : sheets) {
        if (s.moduleId.isEmpty())
            ownSheets.push_back(s.id);
        else
            moduleSheets.insert(s.id);
    }
    const bool collapse = ownSheets.size() == 1 && !used.isEmpty();

    // Own sheets stacked top to bottom, for places on module sheets.
    std::map<QString, Box> ownBox;
    for (const auto &[id, list] : positions) {
        for (const auto &[sheet, pos] : list)
            ownBox[sheet].add(pos);
    }
    std::map<QString, double> stackOffset;
    double stack = 0;
    for (const SchematicSheet &s : sch.sheets) {
        if (!s.moduleId.isEmpty() || !ownBox.count(s.id) || ownBox[s.id].empty())
            continue;
        stackOffset[s.id] = stack - ownBox[s.id].y0;
        stack += ownBox[s.id].y1 - ownBox[s.id].y0 + kSheetGap;
    }

    // Bulkhead pairs: connector -> mate across modules.
    QHash<QString, QString> mateAcross;
    for (const Connector &c : h.connectors) {
        if (c.mateId.isEmpty() || !moduleOf.contains(c.id) || !moduleOf.contains(c.mateId))
            continue;
        if (moduleOf.value(c.id) != moduleOf.value(c.mateId))
            mateAcross.insert(c.id, c.mateId);
    }

    // Pass 1: every item's sheets, apart from bulkhead halves new on a module sheet.
    std::map<QString, std::vector<std::pair<QString, QPointF>>> after;
    std::vector<std::pair<QString, QString>> pending; // (item, module sheet) bulkhead halves to place
    for (const QString &id : items) {
        QSet<QString> allowed;
        if (moduleOf.contains(id))
            allowed.insert(sheetOfModule.value(moduleOf.value(id)));
        if (mateAcross.contains(id))
            allowed.insert(sheetOfModule.value(moduleOf.value(mateAcross.value(id))));
        const std::vector<std::pair<QString, QPointF>> &before = positions[id];
        std::vector<std::pair<QString, QPointF>> list;
        for (const auto &[sheet, pos] : before) {
            if (removed.contains(sheet) || (moduleSheets.contains(sheet) && !allowed.contains(sheet)))
                continue;
            if (collapse && moduleOf.contains(id) && sheet == ownSheets.front())
                continue;
            list.emplace_back(sheet, pos);
        }
        // Where it stood on its own sheets, for a place on a module sheet.
        QPointF from;
        bool fromOwn = false;
        for (const auto &[sheet, pos] : before) {
            if (stackOffset.count(sheet)) {
                from = pos + QPointF(0, stackOffset[sheet]);
                fromOwn = true;
                break;
            }
        }
        if (!fromOwn && !before.empty())
            from = before.front().second;
        for (const QString &sheet : allowed) {
            if (std::any_of(list.begin(), list.end(), [&](const auto &e) { return e.first == sheet; }))
                continue;
            if (mateAcross.contains(id)) {
                pending.emplace_back(id, sheet);
                continue;
            }
            list.emplace_back(sheet, from);
        }
        after[id] = list;
    }
    // Pass 2: bulkhead halves at the right edge of each module sheet, own half inside.
    std::map<QString, Box> sheetBox;
    for (const auto &[id, list] : after) {
        for (const auto &[sheet, pos] : list)
            sheetBox[sheet].add(pos);
    }
    std::map<QString, double> nextY;
    std::map<QString, QPointF> placed; // "item|sheet" -> position
    for (const auto &[id, sheet] : pending) {
        if (placed.count(id + QLatin1Char('|') + sheet))
            continue;
        const QString mate = mateAcross.value(id);
        const bool own = sheetOfModule.value(moduleOf.value(id)) == sheet;
        const QString inside = own ? id : mate, outside = own ? mate : id;
        const Box &box = sheetBox[sheet];
        const double x = box.empty() ? 0 : box.x1 + kEdgeGap;
        if (!nextY.count(sheet))
            nextY[sheet] = box.empty() ? 0 : box.y0;
        const double y = nextY[sheet];
        bool used2 = false;
        for (const auto &[item, at] : {std::pair{inside, QPointF(x, y)}, std::pair{outside, QPointF(x + kMateGap, y)}}) {
            const QString key = item + QLatin1Char('|') + sheet;
            auto &list = after[item];
            if (std::any_of(list.begin(), list.end(), [&](const auto &e) { return e.first == sheet; }))
                continue;
            list.emplace_back(sheet, at);
            placed[key] = at;
            used2 = true;
        }
        if (used2)
            nextY[sheet] += kBulkheadStep;
    }

    // Its own module's sheet first among module sheets when it has no own sheet left.
    for (auto &[id, list] : after) {
        if (!moduleOf.contains(id) || list.empty() || !moduleSheets.contains(list.front().first))
            continue;
        const QString home = sheetOfModule.value(moduleOf.value(id));
        auto it = std::find_if(list.begin(), list.end(), [&](const auto &e) { return e.first == home; });
        if (it != list.end())
            std::rotate(list.begin(), it, it + 1);
    }
    // An own sheet left with nothing on it goes (only when collapsing into module sheets).
    if (collapse) {
        const QString own = ownSheets.front();
        bool empty = true;
        for (const auto &[id, list] : after) {
            if (list.empty() || std::any_of(list.begin(), list.end(), [&](const auto &e) { return e.first == own; }))
                empty = false;
        }
        for (const Note &n : h.notes) {
            if (n.canvas == NoteCanvas::Schematic && sch.resolvedSheetId(n.sheetId) == own)
                empty = false;
        }
        if (empty && sheets.size() > 1) {
            removed.insert(own);
            std::erase_if(sheets, [&](const SchematicSheet &s) { return s.id == own; });
            moduleSheets.remove(own);
            out.notes << tr("Its items are on their module sheets now: removed the sheet %1.")
                             .arg(sheetDisplayName(sch, sch.sheetIndex(own)));
        }
    }

    // Write the item placements.
    const QString first = sheets.front().id;
    for (const QString &id : items) {
        std::vector<std::pair<QString, QPointF>> list = after[id];
        if (list.empty())
            list.emplace_back(first, positions[id].empty() ? QPointF() : positions[id].front().second);
        if (list == positions[id] && !removed.contains(list.front().first))
            continue; // where it was
        SchematicPlacement p = sch.placements.count(id) ? sch.placements.at(id) : SchematicPlacement{};
        const SchematicPlacement old = p;
        p.setSheetPositions(list);
        if (!sch.placements.count(id) || !(old == p))
            sch.placements[id] = p;
    }
    // Wires: drawn on their module's sheet too.
    for (const Wire &w : h.wires) {
        const QString key = Schematic::wireSheetKey(w.id);
        const QString a = moduleOf.value(wireEndItemId(w.endA)), b = moduleOf.value(wireEndItemId(w.endB));
        const QString module = !a.isEmpty() && a == b ? a : QString();
        std::vector<QString> own;
        if (sch.placements.count(key))
            own = sch.sheetsOf(key);
        else if (!module.isEmpty())
            own = wireSheetsBefore[w.id];
        std::vector<QString> list;
        for (const QString &s : own) {
            if (removed.contains(s) || (moduleSheets.contains(s) && s != sheetOfModule.value(module)))
                continue;
            if (collapse && !module.isEmpty() && s == ownSheets.front())
                continue;
            if (std::find(list.begin(), list.end(), s) == list.end())
                list.push_back(s);
        }
        if (!module.isEmpty() && std::find(list.begin(), list.end(), sheetOfModule.value(module)) == list.end())
            list.push_back(sheetOfModule.value(module));
        if (list.empty()) {
            if (sch.placements.count(key))
                sch.placements.erase(key);
            continue;
        }
        std::vector<std::pair<QString, QPointF>> entries;
        for (const QString &s : list)
            entries.emplace_back(s, QPointF());
        SchematicPlacement p = sch.placements.count(key) ? sch.placements.at(key) : SchematicPlacement{};
        p.setSheetPositions(entries);
        sch.placements[key] = p;
    }
    // Dragged wire routes and notes on a removed sheet.
    for (auto it = sch.placements.begin(); it != sch.placements.end();) {
        if (removed.contains(it->second.sheetId) && !moduleField(h, it->first))
            it = sch.placements.erase(it);
        else
            ++it;
    }
    for (Note &n : h.notes) {
        if (n.canvas == NoteCanvas::Schematic && removed.contains(n.sheetId))
            n.sheetId = first;
    }
    sch.sheets = std::move(sheets);
    return out;
}

} // namespace tbh
