// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/HelpDialog.h"

#include <QAction>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QSet>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <algorithm>

namespace tbh::app {

namespace {

QTextBrowser *page(const QString &html, QWidget *parent)
{
    auto *browser = new QTextBrowser(parent);
    browser->setOpenExternalLinks(false);
    browser->setHtml(html);
    return browser;
}

} // namespace

std::vector<HelpDialog::ShortcutEntry>
HelpDialog::collectShortcuts(QWidget *window, const std::vector<std::pair<QWidget *, QString>> &editors)
{
    std::vector<ShortcutEntry> entries;
    QSet<QString> seen;
    for (QAction *action : window->findChildren<QAction *>()) {
        if (action->shortcuts().isEmpty() || action->text().isEmpty())
            continue;
        QString where = tr("Anywhere");
        if (action->shortcutContext() == Qt::WidgetWithChildrenShortcut) {
            QStringList places;
            for (const auto &[editor, name] : editors) {
                if (editor->actions().contains(action))
                    places << name;
            }
            if (places.isEmpty())
                continue; // only reachable from a menu
            where = places.join(QStringLiteral(", "));
        }
        QStringList keys;
        for (const QKeySequence &key : action->shortcuts())
            keys << key.toString(QKeySequence::NativeText);
        QString text = action->text();
        text.remove(QLatin1Char('&'));
        text.remove(QStringLiteral("..."));
        const QString id = text + keys.join(QLatin1Char('|')) + where;
        if (seen.contains(id))
            continue;
        seen.insert(id);
        entries.push_back({text, keys.join(QStringLiteral(", ")), where});
    }
    // Keys the editors handle themselves (not actions).
    entries.push_back({tr("Next / previous item"), QStringLiteral("] / ["), tr("Schematic, Layout")});
    entries.push_back({tr("Nudge selection (10x with Shift)"), tr("Arrow keys"), tr("Schematic, Layout")});
    entries.push_back({tr("Cancel / clear selection"), tr("Esc"), tr("Schematic, Layout")});
    entries.push_back({tr("Edit next row / previous row"), tr("Enter / Shift+Enter"), tr("Pin text editor")});
    entries.push_back({tr("Edit next / previous cell"), tr("Tab / Shift+Tab"), tr("Pin text editor")});
    std::stable_sort(entries.begin(), entries.end(), [](const ShortcutEntry &a, const ShortcutEntry &b) {
        return a.where < b.where;
    });
    return entries;
}

HelpDialog::HelpDialog(const std::vector<ShortcutEntry> &shortcuts, Page start, QWidget *parent)
    : QDialog(parent)
    , m_tabs(new QTabWidget(this))
{
    setWindowTitle(tr("Help"));
    resize(760, 600);

    const QString gettingStarted = tr(
        "<h2>Getting started</h2>"
        "<ol>"
        "<li><b>Schematic tab.</b> Add connectors (<b>C</b>). Set the pin count with "
        "<b>&minus;</b>/<b>+</b> in the header or by typing it, and fill labels in bulk with "
        "<i>Pin labels...</i> in Properties. Double-click a pin to type its label or circuit.</li>"
        "<li><b>Draw wires</b> by dragging from a pin, or the short lead next to it, to another pin or a "
        "splice (<b>S</b> adds one), or to empty space for a flying lead. <b>F</b> adds a flying lead and "
        "<b>E</b> an eyelet: drag from the short lead on either side to a pin to wire it, and set the end "
        "type (ring terminal, bare end), label and terminal P/N in Properties. <b>G</b> adds a ground eyelet; "
        "any splice or free end can show a ground, chassis ground or power symbol (Symbol in Properties). "
        "A pin's circuit text is copied to an empty pin at the other end, through any splices, and "
        "renaming it renames the pins and wires there that still had the old text (clear a pin's text "
        "first to give it its own). Preferences can turn on suggestions while typing circuit text. "
        "Set color, stripe, gauge and wire type in Properties; select "
        "several wires to change them together. Drag a selected wire's end to move it, or drag the wire "
        "sideways to move its vertical run so parallel wires do not overlap. Click a group in the "
        "<i>Project</i> tab (e.g. Splices) to select and show all of them, or an entry to find it. "
        "<b>F12</b> folds the panels to strips for the most canvas, and opens them again. <i>Arrange &gt; Untangle "
        "Wire Runs</i> does this for the selected wires (or all on the sheet): runs clear of other "
        "items and never on or against another wire's line. A splice or eyelet with several wires "
        "on one side draws a bar with one entry per wire, so each wire stays visible.</li>"
        "<li><b>Vehicle.</b> The Layout tab's <i>Vehicle</i> tab shows the vehicle's factory body in 3D: "
        "pick the vehicle at the top, drag to turn, Shift-drag to pan, wheel to zoom, and cut it away to "
        "see inside. The body is reference only; values not yet checked on the car are marked [VERIFY]. "
        "To put the new harness in: add the parts you are fitting as components (their size, and their "
        "ports with the face and spot each is on, measured facing that face: right of center and up "
        "from it, and the connector plugged in; start from the parts "
        "library, and save yours back to it) in the list beside the view; pick a component, or anything in <i>Not in "
        "the vehicle yet</i>, choose <i>Place</i> and click where it goes, and the next one is picked. "
        "Select a segment, choose <i>Route</i> and click the points it runs through, or press "
        "<i>Along panels</i> to lay the selected segments (or all) along the body; a routed segment's "
        "length is its route's. Drag a wire anywhere along its run to pull it where it should go (a "
        "route pin holds it there), and drag pins and mounts to move them; drag an empty spot to turn "
        "the view. A route through a body panel shows in Problems until it gets a bulkhead or a "
        "grommet: right-click its red marker.</li>"
        "<li><b>Modules and bulkheads.</b> Add modules in the harness properties (click an empty spot) "
        "and pick each connector's, splice's and lead's module in Properties. To take a harness through a "
        "panel, select the layout segment where it crosses and choose <i>Arrange &gt; Insert Bulkhead</i>: "
        "the wires there are cut and carried across a mated receptacle and plug, sized from the parts "
        "library by each wire's gauge and design current. A cable too big for the multi-pin housings "
        "goes on a one-pole power feed-thru (e.g. RADLOK), which keeps no spare cavity; its stud side "
        "takes a ring lug you choose. If Insert stays off, the reason is at the top of the preview.</li>"
        "<li><b>Wire without dragging.</b> In a connector's pin table, type where a pin goes in "
        "<i>Wired to</i> (e.g. <i>ECU : 12</i>, a splice or a flying lead; commas for several), or "
        "right-click a pin and choose <i>Connect Pin To...</i>. Select several cells to wire many pins "
        "at once. Every wire gets a unique <b>circuit ID</b> (C001, C002, ...), shown in Properties, "
        "the cut list and pinouts; the Problems panel flags an ID used twice.</li>"
        "<li><b>Fill many cells.</b> In the pin table, select several cells and type, paste (Ctrl+V) "
        "or press Delete to change them all; Ctrl+C copies them.</li>"
        "<li><b>Labels.</b> On the Layout tab, right-click a segment and choose <i>Add Label Here</i>, "
        "then type what is printed on it (double-click a label to change it later). Drag a label along "
        "its segment, or type its distance in Properties, where you also set its part number and an "
        "optional protective cover such as clear heat shrink with its length. The BOM counts labels "
        "and adds the cover length to the sleeving totals.</li>"
        "<li><b>Backshells and strain relief.</b> A connector's Properties take a backshell part "
        "number and a strain relief part number (e.g. the zip tie or clamp on the backshell). On the "
        "Layout tab, right-click a segment and choose <i>Add Zip Tie Here</i>, or right-click a branch "
        "point for <i>Add Zip Tie at Branch</i> (it goes on the trunk at the breakout). Each new label or "
        "tie starts with the last one's part number. All are counted in the BOM.</li>"
        "<li><b>Factory harness and add-ons.</b> To tap into or copy an existing (factory) harness, "
        "draw it, then tick <i>Factory</i> in Properties for its wires and connectors: they are drawn "
        "dashed and left out of the BOM, cut list and pinouts (add-on wires into a factory connector "
        "still count their terminals). Right-click a wire and choose <i>Cut Wire Here</i> to cut it in "
        "two; right-click a cut end and choose <i>Replace Cut with Splice</i>, drag the other piece's "
        "end onto the splice if it continues, and draw the add-on wires from the splice. When the wire "
        "is routed in the layout, <i>Cut Wire Here</i> asks how far along it the cut is; both cut ends "
        "go to that one point in the loom, labeled with its distance from the nearest factory connector "
        "(drag one cut end onto the other to join cut ends placed apart). A cut made before the wire "
        "was routed is placed like a splice: both cut ends go to one point; drag it onto the loom, or "
        "draw its branch from a connector and type the distance. In the layout the factory "
        "harness is faded (<i>View &gt; Show Factory Harness</i> hides it), and the build package "
        "prints the layout both with it and as the add-on only.</li>"
        "<li><b>Twisted and shielded cables.</b> Select two or more wires (any number), right-click "
        "and choose <i>Make Twisted / Shielded Cable</i>. Each wire keeps its own ends, so it still goes "
        "to any pin, splice, flying lead or eyelet. Where the wires leave a connector side by side, the "
        "schematic draws them twisting around each other in their own colors, however many there are, "
        "with a dashed outline for a shield; otherwise a small tag on each wire. In the layout the "
        "cable's wires twist around each other along the bundle. In the cable's Properties: twisted or not, one twist every (printed), built from "
        "loose wires or bought, part numbers and the jacket diameter. <i>Add Shield Wire</i> adds the "
        "shield as a dotted wire with a loose end at each end of the cable: drag each end onto a splice, "
        "an eyelet or a pin, e.g. splice the shield and run a ground wire from the splice to a ground "
        "eyelet; a loose (bare) end means trimmed back. A wire can be in several cables, such as two "
        "twisted pairs under one overall shield. Wires of a cable you twist yourself are longer by the "
        "twist take-up (harness settings, an approximate 5 % by default). A bought cable is one BOM line "
        "by length (its wires stay in the cut list for each breakout) and its jacket sets the bundle size; "
        "a built cable's shield is counted as braid. Delete on a cable only ungroups its wires. The "
        "Problems panel warns when a twisted cable's wires take different routes in the layout.</li>"
        "<li><b>Connector parts library.</b> <i>Edit &gt; Parts Library</i> holds connector housings and "
        "the terminals, seals and cavity plugs made for them (Deutsch DT/DTM/DTP, AMPSEAL and Molex CMC "
        "are included, marked <i>approx.</i>: check them against the manufacturer's drawings). Add your "
        "own there or with <i>Import Parts CSV...</i> (<i>Save CSV Template...</i> shows the columns). "
        "Pick a housing in a connector's <i>Part number</i> to fill its pins; the terminal, seal and plug "
        "cells then list the parts made for it first. The Problems panel warns when a terminal or seal "
        "does not take its wire's size or insulation diameter, or is not listed for the housing.</li>"
        "<li><b>Sheets.</b> A large schematic can be split into sheets, like pages: the tabs above the "
        "schematic switch sheets, <b>+</b> adds one, double-click renames, and right-click moves or "
        "deletes one (its items move to the sheet before it). Right-click items, or use <i>Arrange &gt; "
        "Move to Sheet</i>, to move them. One connector or splice can be on several sheets, e.g. the ECU "
        "on an injector sheet and a coil sheet: paste it onto another sheet, use <i>Place &gt; Add "
        "Existing Item to Sheet</i>, or <i>Arrange &gt; Also Show on Sheet</i>. It stays one item in "
        "the layout and BOM, each wire stays on the sheet it was drawn on, and Delete on a shared item "
        "only removes it from that sheet. A wire can be shown on several sheets too (copy it with "
        "its ends, or <i>Also Show on Sheet</i>), e.g. a power feed to a splice: still one wire to "
        "cut. A wire to another sheet ends in a tag naming the other end "
        "and its sheet; double-click the tag to go there. The PDF build package prints all sheets "
        "side by side, then one page per sheet.</li>"
        "<li><b>Layout tab.</b> Double-click each item under <i>Not in the layout yet</i> to place it (or press "
        "<b>Place All</b> to drop them all in, slightly offset; once all are placed the list folds to a "
        "strip at the canvas edge, and its arrow folds or opens it by hand), add "
        "branch points (<b>B</b>), and draw segments by dragging the short lead on the side of a point (or "
        "anywhere on it with the Segment tool, <b>W</b>). Type each branch "
        "length: the drawing does not need to be to scale. A splice lives inside the sleeving: place it, "
        "then drag it onto a bundle. The bundle is split there; double-click the splice to type its "
        "distance from one end, and the bundle keeps its total length.</li>"
        "<li><b>Both at once.</b> <i>View &gt; Split Schematic and Layout</i> (<b>Ctrl+\\</b>, or the "
        "<i>Split View</i> button by the tabs) shows the two editors together; <i>View &gt; Split "
        "Direction</i> picks side by side or stacked. Menu commands act on the editor you last clicked.</li>"
        "<li><b>Settings.</b> With nothing selected, Properties shows the harness settings: end "
        "allowances, service loop, twist take-up, rounding and waste factors.</li>"
        "<li><b>Check.</b> Select a wire to see its cut length and how it was calculated. Select anything "
        "to highlight what it connects to. The <i>Problems</i> panel lists unrouted wires.</li>"
        "<li><b>Sleeving.</b> Select a segment to see its bundle diameter and pick sleeving; the "
        "recommended size follows your wires.</li>"
        "<li><b>BOM tab.</b> Review wire, cut list, cables, sleeving and parts, add other items, and export "
        "CSV.</li>"
        "</ol>"
        "<p>Every change can be undone. Unsaved work is autosaved for recovery (see Preferences; the "
        "status bar shows when it last ran). After a crash, File &gt; Recover Unsaved Work opens it. Wire "
        "and sleeving sizes shipped with the app are approximate: check them in "
        "<i>Edit &gt; Parts Library</i>.</p>"
        "<p>This application makes no network connections.</p>");

    const QString mouse = tr(
        "<h2>Mouse</h2>"
        "<table cellpadding='4'>"
        "<tr><td><b>Wheel</b></td><td>Zoom around the pointer (over a scrolling connector: scroll its "
        "rows; Ctrl+wheel always zooms). With <i>Scroll wheel pans</i> in Preferences, the wheel or "
        "two-finger scroll pans and Ctrl+wheel zooms</td></tr>"
        "<tr><td><b>Pinch</b></td><td>Zoom (touchpads that report pinch gestures, and touchscreens)</td></tr>"
        "<tr><td><b>Touchscreen</b></td><td>One finger works like the left button: tap to click, "
        "double tap to double-click, drag to drag. Two fingers pinch to zoom and move together to "
        "pan</td></tr>"
        "<tr><td><b>Drag on empty space</b></td><td>Pan (a click there still clicks). Preferences can "
        "switch this to middle drag, right drag (a right-click without moving still opens the menu) or "
        "Space + left drag; a middle drag always pans</td></tr>"
        "<tr><td><b>Shift + drag on empty space</b></td><td>Select with a rectangle (a plain drag does "
        "this when panning is set to another button)</td></tr>"
        "<tr><td><b>Drag a connector header</b></td><td>Move it</td></tr>"
        "<tr><td><b>Drag from a pin row or its lead</b></td><td>Draw a wire (a splice's lead works "
        "too)</td></tr>"
        "<tr><td><b>Drag a layout point's lead</b></td><td>Draw a segment to another point, or to empty "
        "space for a new branch point</td></tr>"
        "<tr><td><b>Drop a branch point onto another point</b></td><td>Join the two points</td></tr>"
        "<tr><td><b>Drag a selected segment's middle handle</b></td><td>Curve the segment (drag back to "
        "straighten, or right-click &gt; Straighten Segment)</td></tr>"
        "<tr><td><b>Double-click a note</b></td><td>Edit its text (clear it to delete the note); "
        "notes work on the schematic and the layout (Place &gt; Add Note, N)</td></tr>"
        "<tr><td><b>Drag a selected wire's end</b></td><td>Move the end (the round handle) to another pin, "
        "splice, flying lead or eyelet, or to empty space for a new flying lead</td></tr>"
        "<tr><td><b>Drag an outline's edge</b></td><td>Move the outline and everything inside it "
        "(Place &gt; Add Outline, O, draws one around the selected items); drag its corner handle "
        "to resize it, double-click its title to rename it</td></tr>"
        "<tr><td><b>Drag a flying lead's or eyelet's lead</b></td><td>Draw a wire from it</td></tr>"
        "<tr><td><b>Click a pin row</b></td><td>Select that pin (highlights its wires)</td></tr>"
        "<tr><td><b>Double-click text</b></td><td>Edit it (pin label, circuit, connector name, wire "
        "name, segment length)</td></tr>"
        "<tr><td><b>Ctrl+click</b></td><td>Add to or remove from the selection</td></tr>"
        "</table>");

    auto *table = new QTableWidget(int(shortcuts.size()), 3, this);
    table->setHorizontalHeaderLabels({tr("Action"), tr("Keys"), tr("Where")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAccessibleName(tr("Keyboard shortcuts"));
    for (int r = 0; r < int(shortcuts.size()); ++r) {
        table->setItem(r, 0, new QTableWidgetItem(shortcuts[size_t(r)].action));
        table->setItem(r, 1, new QTableWidgetItem(shortcuts[size_t(r)].keys));
        table->setItem(r, 2, new QTableWidgetItem(shortcuts[size_t(r)].where));
    }
    table->resizeColumnsToContents();
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);

    m_tabs->addTab(page(gettingStarted, this), tr("Getting Started"));
    m_tabs->addTab(table, tr("Keyboard Shortcuts"));
    m_tabs->addTab(page(mouse, this), tr("Mouse"));
    m_tabs->setCurrentIndex(int(start));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(buttons);
}

} // namespace tbh::app
