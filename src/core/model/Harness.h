// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Value types for the harness data model (PROJECT_PLAN.md section 5).
// Entities reference each other by stable string ids, never by pointer or index.
// All lengths are stored in millimeters regardless of the display unit.
// Each entity keeps `extra`: JSON keys this version does not understand, preserved on save.

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QPointF>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include "vehicle/VehiclePackage.h" // vehicle::Vec3

#include <map>
#include <optional>
#include <variant>
#include <vector>

namespace tbh {

inline constexpr int kMinPins = 1;
inline constexpr int kMaxPins = 999;

// New random UUID without braces.
QString newId();

// Display unit for lengths. Lengths are always stored in millimeters.
enum class Units { Inches, Millimeters, Centimeters };
// "in" | "mm" | "cm"; used in files and settings, and as the display symbol.
QString unitsSymbol(Units units);
std::optional<Units> unitsFromSymbol(const QString &symbol);
// Length conversion between millimeters (storage) and a display unit.
double mmToUnits(double mm, Units units);
double unitsToMm(double value, Units units);
enum class Gender { None, Male, Female };
enum class GaugeSystem { Awg, Mm2 };
// Cut: where an existing (factory) wire was cut, e.g. to splice an add-on harness into it.
enum class FreeEndKind { FlyingLead, Eyelet, RingTerminal, Bare, Cut };
// End types used to look up strip/terminal allowances.
enum class EndType { Pin, Splice, FlyingLead, Eyelet, RingTerminal, Bare };
// Built: loose wires twisted / shielded by the builder. Bought: a ready-made cable.
enum class CableSource { Built, Bought };
// Which lead of a splice or free end a wire end uses on the schematic (in the item's own
// left/right). Auto: a splice wire meets the dot, a free end wire the lead facing it.
enum class WireLead { Auto, Left, Right };
// Drawn on a splice or free end on the schematic only, so a ground or supply point stands out
// at a glance. The part itself (layout, BOM) does not change.
enum class SchematicSymbol { None, Ground, ChassisGround, Power };
enum class LayoutNodeType { Connector, Branch, Splice, FlyingLead, Eyelet };
// Only Full in v1 (sleeving covers the whole segment).
enum class SleevingCoverage { Full };

struct Settings {
    double packingFactor = 0.70;
    double serviceLoopPercent = 0.0;
    // Missing entries mean 0 mm.
    std::map<EndType, double> stripAllowanceMm;
    double wasteFactorWirePercent = 5.0;
    double wasteFactorSleevingPercent = 5.0;
    double lengthRoundingIncrementMm = 1.0;
    double sleevingDiameterMarginPercent = 10.0;
    // Extra length a conductor of a built twisted cable needs for its twist, as a percentage
    // of its run. Approximate default; depends on the twist rate and wire size.
    double twistTakeUpPercent = 5.0;
    // Longest run a twisted or shielded cable's wires may take untwisted and unshielded past
    // the breakout at each end, to their pins or splices. Unset: not checked (the Problems
    // panel says so). The value comes from the build standard or the device maker.
    std::optional<double> maxUntwistedMm;
    // Longest run a loom may take in the vehicle between supports (mounts, and the connectors
    // and components at its ends). Unset: not checked. From the build standard.
    std::optional<double> maxSupportSpacingMm;
    QJsonObject extra;

    bool operator==(const Settings &) const = default;
};

// One harness that is built and installed as a unit, with its own build print, BOM and
// form board. A vehicle file holds several, joined at bulkhead connectors. Connectors,
// splices and free ends name their module; a wire belongs to the module of its ends, so a
// wire never runs between two modules (a bulkhead's mated pins carry the circuit across).
struct Module {
    QString id;
    QString name; // e.g. "Engine", "Front body"
    QString partNumber;
    QString notes;
    QJsonObject extra;

    bool operator==(const Module &) const = default;
};

// A face of a component's box, in its own axes: end (+x) and other end (-x) across its
// length, side (+y) and other side (-y) across its width, top (+z, away from where it mounts)
// and bottom (-z).
enum class ComponentFace { End, OtherEnd, Side, Top, OtherSide, Bottom };

// What a component connection is: a connector the harness plugs into, a vacuum or pressure
// fitting, a service socket (USB, serial, SD card), or something else.
enum class PortKind { Connector, Vacuum, Service, Other };

// A connection on a component, and where it sits: a face, and a spot on that face measured
// from the face's center: `across` along its first direction and `up` along its second
// (end faces: width, height; side faces: length, height; top and bottom: length, width).
// `across` is stored along the box's own +axis; the component dialog shows and takes it as
// right of center as you face the face (calc::FaceAxes::acrossRight).
struct ComponentPort {
    QString id; // unique within its component
    QString name; // e.g. "MS3X DB37"
    PortKind kind = PortKind::Connector;
    QString partNumber; // e.g. its mating connector or fitting
    std::optional<ComponentFace> face; // unset: not known yet
    std::optional<double> acrossMm;
    std::optional<double> upMm;
    bool positionConfirmed = false; // measured on the part ([CONFIRMED]); otherwise [VERIFY]
    QString connectorId; // in a harness: the connector plugged in here
    QString notes;
    QJsonObject extra;

    bool operator==(const ComponentPort &) const = default;
};

// A part being added to the vehicle (an ECU, a fuse and relay panel), drawn in the Vehicle
// view as its outside box. The connectors plugged into its ports sit at those ports and move
// with it (their layout points' LayoutNode::vehiclePos).
struct Component {
    QString id;
    QString name; // e.g. "ECU"
    QString partNumber; // also the key of its library part (Library::componentParts), if any
    QString manufacturer;
    vehicle::Vec3 sizeMm; // the body's box: length (x), width (y), height (z) in its own axes
    std::optional<double> flangeLengthMm; // overall length with its mounting flanges, if longer
    QString sizeSource;   // where the size comes from, e.g. a maker's drawing
    bool sizeConfirmed = false; // measured on the part ([CONFIRMED]); otherwise [VERIFY]
    std::vector<ComponentPort> ports;
    QString mountingNotes; // e.g. the maker's limits on where it may go
    // In the vehicle: the center of the box, its z axis (out of the surface it mounts on) and
    // its turn about that axis. Unset vehiclePos = not placed yet.
    std::optional<vehicle::Vec3> vehiclePos;
    vehicle::Vec3 up{0, 0, 1};
    double turnDeg = 0;
    QString notes;
    QJsonObject extra;
    // vehiclePos is a first estimate, as LayoutNode::vehicleEstimated.
    bool vehicleEstimated = false;

    bool operator==(const Component &) const = default;
};

struct HarnessInfo {
    QString name;
    QString description;
    QString partNumber;
    QString revision;
    QString author;
    Units units = Units::Inches;
    // The vehicle package (vehicle::Package::id) the harness is for; empty = none.
    QString vehiclePackage;

    bool operator==(const HarnessInfo &) const = default;
};

struct Pin {
    QString id;
    QString label; // free-form: "1", "A1", "+", "GND", ...
    QString circuitText;
    QString terminalPartNumber;
    QString sealPartNumber;
    bool isCavityPlug = false;  // unused cavity fitted with a blind plug
    QString plugPartNumber;     // that plug's part number
    QString notes;
    QJsonObject extra;

    bool operator==(const Pin &) const = default;
};

struct Connector {
    QString id;
    QString label;
    QString partNumber;
    QString manufacturer;
    QString description;
    Gender gender = Gender::None;
    QString notes;
    std::vector<Pin> pins; // ordered, kMinPins..kMaxPins
    QString backshellPartNumber;     // empty = none
    QString strainReliefPartNumber;  // e.g. the zip tie or clamp on the backshell; empty = none
    bool factory = false; // already exists (factory harness): drawn dimmed, not built or counted
    QString moduleId; // Module::id; empty = none
    // The connector this one mates with (both name each other): a bulkhead's other half, or
    // any mated pair. Pins mate by label. Empty = none.
    QString mateId;
    // Bulkhead: the body panel this connector mounts through, e.g. "Firewall". Empty = not
    // panel mounted.
    QString panel;
    QJsonObject extra;

    bool operator==(const Connector &) const = default;
};

struct PinRef {
    QString connectorId;
    QString pinId;
    bool operator==(const PinRef &) const = default;
};

struct SpliceRef {
    QString spliceId;
    bool operator==(const SpliceRef &) const = default;
};

struct FreeEndRef {
    QString freeEndId;
    bool operator==(const FreeEndRef &) const = default;
};

using WireEnd = std::variant<PinRef, SpliceRef, FreeEndRef>;

struct Gauge {
    double value = 0.0;
    GaugeSystem system = GaugeSystem::Awg;
    bool operator==(const Gauge &) const = default;
};

struct Wire {
    QString id;
    QString name; // circuit name / text
    WireEnd endA;
    WireEnd endB;
    QString baseColor;   // standard color name or #rrggbb
    QString stripeColor; // empty = no stripe
    Gauge gauge;
    QString wireTypeId; // library reference, empty = unassigned
    std::optional<double> lengthOverrideMm;
    std::vector<QString> routeSegmentIds; // manual route override, empty = automatic
    QString circuitId; // unique circuit number for build prints, e.g. "C001" (nextCircuitId)
    bool factory = false; // already exists (factory harness): drawn dimmed, not cut or counted
    WireLead leadA = WireLead::Auto; // splice/free end lead each end uses; ignored on pins
    WireLead leadB = WireLead::Auto;
    // Design current: what the circuit draws, or its fuse rating; sizes bulkhead contacts.
    // Unset = not known. currentSource says where it came from, e.g. "fuse F3" or a datasheet.
    std::optional<double> currentA;
    QString currentSource;
    QJsonObject extra;

    bool operator==(const Wire &) const = default;
};

// Wires that run together as one cable: twisted (pair, triple, quad...), shielded, both, or
// a bought multi-conductor cable. Each conductor is an ordinary wire with its own two ends.
// A wire may be a conductor of several cables, e.g. two twisted pairs under one overall shield.
struct Cable {
    QString id;
    QString label; // e.g. "TP1", "CAN"
    std::vector<QString> wireIds; // conductors: 2 or more, each once
    bool twisted = true;
    std::optional<double> layLengthMm; // length of one full twist; printed only
    // The shield (braid or foil) as a wire of its own, so each of its ends can go to a pin,
    // splice, eyelet or a bare end (trimmed back). Empty = not shielded. Never a conductor
    // of this or any cable, nor the shield of another.
    QString shieldWireId;
    CableSource source = CableSource::Built;
    QString partNumber;               // bought: the cable
    std::optional<double> jacketOdMm; // bought: the jacket's outer diameter
    QString shieldPartNumber;         // built: the braid or foil
    QString notes;
    QJsonObject extra;

    bool shielded() const { return !shieldWireId.isEmpty(); }
    // A conductor or the shield.
    bool contains(const QString &wireId) const;
    bool operator==(const Cable &) const = default;
};

struct Splice {
    QString id;
    QString label;
    QString partNumber;
    SchematicSymbol symbol = SchematicSymbol::None;
    QString moduleId; // Module::id; empty = none
    QJsonObject extra;

    bool operator==(const Splice &) const = default;
};

// A wire end that is not on a connector or splice: flying lead, eyelet, ring terminal or
// bare end. Placed on the schematic like a splice; one or more wires end on it.
struct FreeEnd {
    QString id;
    FreeEndKind kind = FreeEndKind::FlyingLead;
    QString label;              // empty = none
    QString terminalPartNumber; // empty = none
    SchematicSymbol symbol = SchematicSymbol::None; // Power: the label names the supply, e.g. "12V+"
    // Cut ends only: the other cut end of the same cut, which shares its point in the layout.
    // Empty = not known (cuts made before this was recorded).
    QString pairedCutId;
    QString moduleId; // Module::id; empty = none
    QJsonObject extra;

    bool operator==(const FreeEnd &) const = default;
};

struct LayoutNode {
    QString id;
    LayoutNodeType type = LayoutNodeType::Branch;
    QString refId; // connector/splice/free end id for those node types, else empty
    QPointF position;
    QJsonObject extra;
    // Splice and free end nodes only: further splices or free ends at the same point in the
    // loom as `refId`: splices side by side (the same distance from a connector), or the two
    // cut ends of a cut wire.
    std::vector<QString> sharedRefIds;
    // Where the point sits in the vehicle (millimeters, vehicle package axes); unset = not
    // placed in the Vehicle view yet.
    std::optional<vehicle::Vec3> vehiclePos;
    // Put in the layout by the app when its item got wires in the schematic
    // (model/LayoutAttach.h): flagged until the user moves or confirms it.
    bool autoPlaced = false;
    // vehiclePos is a first estimate (e.g. seeded from a topology file), not where the user put
    // it: flagged until it is placed by hand in the Vehicle view or confirmed.
    bool vehicleEstimated = false;

    bool operator==(const LayoutNode &) const = default;
};

struct LayoutSegment {
    QString id;
    QString nodeA;
    QString nodeB;
    double lengthMm = 0.0; // entered value, not derived from drawing
    QString label;
    QString sleevingId; // library reference, empty = none
    SleevingCoverage sleevingCoverage = SleevingCoverage::Full;
    // Drawing only: the control point of a curved segment (quadratic Bezier) in the frame of
    // its ends, so the curve follows when they move: control = A + x * (B - A) + y * n, with
    // n = (B - A) turned 90 degrees, (-dy, dx). nullopt = straight.
    std::optional<QPointF> bend;
    QJsonObject extra;
    // Segments carrying only factory wires: the sleeving is added by this build (e.g. over
    // a cut and splice into the factory harness), so the BOM counts it. Without this, such a
    // segment's sleeving is taken to be the factory harness's own and is left out.
    bool addOnSleeving = false;
    // In the vehicle: the points the loom runs through between its two ends (both ends must
    // be placed, LayoutNode::vehiclePos), in order from node A.
    std::vector<vehicle::Vec3> vehiclePath;
    // Body panels (vehicle::Panel ids) the loom goes through by a grommet, not a bulkhead.
    QStringList grommetPanels;
    // lengthMm was measured on the car ([CONFIRMED]): it stands even when the segment is
    // routed in the vehicle. Otherwise a routed segment's length is its route's
    // (calc::segmentLengthMm).
    bool lengthLocked = false;
    // vehiclePath is the router's (EditOps::autoRouteSegments): it settles again when an end,
    // a mount or a pin moves. False: the points were placed by hand and stay.
    bool routeAuto = false;

    bool operator==(const LayoutSegment &) const = default;
};

// Which canvas a note is drawn on.
enum class NoteCanvas { Schematic, Layout };

// Free text on a canvas. Drawing only.
// Something fitted along the loom, counted in the BOM: an identification label (with an
// optional protective cover such as clear heat shrink), a tie / strain relief, or a mount
// that holds the loom to the body (clip, clamp, tie mount). It sits on a layout segment,
// `offsetMm` from the segment's nodeA along its length (calc::segmentLengthMm).
// A pin is no part: a point in the vehicle the segment's route must pass through, set by
// dragging the route (drawn and counted nowhere else).
enum class AccessoryKind { Label, Tie, Mount, Pin };

struct LayoutAccessory {
    QString id;
    AccessoryKind kind = AccessoryKind::Label;
    QString segmentId;
    double offsetMm = 0.0;
    QString text;            // labels: what is printed on it
    QString partNumber;      // label stock, tie part
    QString coverSleevingId; // labels: protective cover (library sleeving id), empty = none
    double coverLengthMm = 0.0;
    QString notes;
    QJsonObject extra;
    // Mounts and pins: where it is fixed in the vehicle (the segment's route passes through it)
    // and the body panel it is fixed to. Unset = not placed in the vehicle.
    std::optional<vehicle::Vec3> vehiclePos;
    QString panelId;

    bool operator==(const LayoutAccessory &) const = default;
};

struct Note {
    QString id;
    NoteCanvas canvas = NoteCanvas::Layout;
    QString text;
    QPointF position; // top left of the text
    QString sheetId;  // schematic notes: the sheet it is on; empty = first sheet
    // Schematic notes only: set = an outline (e.g. an assembly such as a steering wheel),
    // drawn as a dashed box of this size from `position` with the text as its title.
    // Moving the outline moves what lies inside it. Drawing only, like any note.
    std::optional<QSizeF> frameSize;
    QJsonObject extra;

    bool operator==(const Note &) const = default;
};

// Where an item sits on the schematic canvas. Presentation only.
struct SchematicPlacement {
    QPointF position;       // on the home sheet `sheetId`
    bool collapsed = false;
    int maxVisibleRows = 0; // connectors: rows shown before scrolling; 0 = show all
    // Connectors, splices, free ends: their home sheet; empty = first sheet.
    // Wire sheet entries (see Schematic::wireSheetKey): the sheet the wire is drawn on.
    QString sheetId;
    // Connectors, splices, free ends shown on further sheets: sheet id -> position there.
    // The item is the same on every sheet (one connector, one splice in the layout and BOM).
    std::map<QString, QPointF> alsoOn;
    QJsonObject extra;

    // Every sheet the item is shown on with its position there, home sheet first.
    // `resolvedHome` is Schematic::resolvedSheetId(sheetId).
    std::vector<std::pair<QString, QPointF>> sheetPositions(const QString &resolvedHome) const;
    // Replaces the sheets the item is shown on; the first entry becomes the home sheet.
    // Must not be empty.
    void setSheetPositions(const std::vector<std::pair<QString, QPointF>> &positions);
    // Position on `sheet`, or nullopt when not shown there.
    std::optional<QPointF> positionOn(const QString &resolvedHome, const QString &sheet) const;
    // Sets the position on `sheet`, adding the sheet if the item is not shown there yet.
    void setPositionOn(const QString &resolvedHome, const QString &sheet, const QPointF &position);

    bool operator==(const SchematicPlacement &) const = default;
};

// One page of the schematic. Each sheet has its own canvas coordinates; a wire whose ends
// are on different sheets is drawn on each as a lead to an off-sheet tag.
struct SchematicSheet {
    QString id;
    QString name; // empty = "Sheet N" by position
    QJsonObject extra;
    // Built for this module (model/ModuleSheets.h): shows the module's items and wires and its
    // bulkheads. Empty = a sheet of the user's own.
    QString moduleId;

    bool operator==(const SchematicSheet &) const = default;
};

inline const QString kDefaultSheetId = QStringLiteral("sheet1");

struct Schematic {
    // Key: connector, splice or free end id, or a wire id
    // for a wire whose route was dragged (position.x is the x of its vertical run).
    std::map<QString, SchematicPlacement> placements;
    // Never empty. Items whose sheetId is empty or unknown are on the first sheet.
    std::vector<SchematicSheet> sheets{SchematicSheet{kDefaultSheetId, {}, {}}};
    QJsonObject extra;

    // Index of the sheet `sheetId` resolves to (0 for empty or unknown ids).
    int sheetIndex(const QString &sheetId) const;
    // Resolved sheet id of an item placement or a note's sheetId.
    QString resolvedSheetId(const QString &sheetId) const { return sheets[size_t(sheetIndex(sheetId))].id; }
    // Home sheet of the item with this placement key (first sheet without a placement).
    QString sheetOf(const QString &placementKey) const;
    // True if the item is shown on `sheetId` (an item without a placement is on the first sheet).
    bool isOnSheet(const QString &placementKey, const QString &sheetId) const;
    // Sheets the item is shown on, in sheet order.
    std::vector<QString> sheetsOf(const QString &placementKey) const;
    // Position of the item on `sheetId`; nullopt without a placement or when not shown there.
    std::optional<QPointF> positionOn(const QString &placementKey, const QString &sheetId) const;
    // Key of the placement entry holding the sheet a wire was drawn on (its sheetId only).
    static QString wireSheetKey(const QString &wireId) { return wireId + QStringLiteral("#sheet"); }

    bool operator==(const Schematic &) const = default;
};

// A BOM line the user adds by hand (tape, zip ties...), saved in bom.json.
struct BomExtra {
    QString id;
    QString partNumber;
    QString description;
    double quantity = 1.0;
    QString unit; // free text, e.g. "ea", "roll", "ft"
    QString notes;
    QJsonObject extra;

    bool operator==(const BomExtra &) const = default;
};

// ---- Parts libraries (5.7) ----------------------------------------------------------
// Wire types with outer diameters, and sleeving. Each user keeps a library; a harness file
// embeds the entries it uses so it opens the same way on another machine. Shipped seed
// values are approximate.

struct WireOuterDiameter {
    Gauge gauge;
    double odMm = 0.0; // insulated outer diameter
    bool operator==(const WireOuterDiameter &) const = default;
};

struct WireType {
    QString id;
    QString name; // e.g. "GXL"
    std::vector<WireOuterDiameter> outerDiameters;
    // Shipped seed data not verified by the user; the UI must label it approximate.
    bool approximate = false;
    QJsonObject extra;

    // OD for an exact gauge match, or nullopt.
    std::optional<double> outerDiameterMm(const Gauge &gauge) const;
    bool operator==(const WireType &) const = default;
};

enum class SleevingKind { Braided, SplitLoom, HeatShrink, Other };

struct Sleeving {
    QString id;
    QString family;    // the "type" the user picks, e.g. "PET braided"
    SleevingKind kind = SleevingKind::Other;
    QString sizeLabel; // e.g. "1/4 in"
    double innerDiameterMm = 0.0; // nominal / as-supplied inner diameter
    std::optional<double> recoveredDiameterMm; // heat shrink: fully recovered diameter
    bool approximate = false; // see WireType::approximate
    QJsonObject extra;

    bool operator==(const Sleeving &) const = default;
};

// Connector parts are identified by part number (what pins and connectors store), unique
// per kind.

// A terminal, seal or cavity plug that goes in a connector cavity.
enum class PinPartKind { Terminal, Seal, Plug };

struct PinPart {
    PinPartKind kind = PinPartKind::Terminal;
    QString partNumber;
    QString manufacturer;
    QString description;
    // Terminals: accepted conductor size, smallest and largest (each may be AWG or mm2,
    // compared by cross-section). Empty = not specified.
    std::optional<Gauge> wireMin;
    std::optional<Gauge> wireMax;
    // Terminals and seals: accepted insulation outer diameter.
    std::optional<double> insulationMinMm;
    std::optional<double> insulationMaxMm;
    // Terminals: the contact size it is, e.g. "16" for a Deutsch size 16 contact. Empty = not
    // specified. A housing's cavities take one size (ConnectorPart::contactSize).
    QString contactSize;
    // Terminals: rated continuous current in amps from the maker's data. Unset = not known.
    std::optional<double> ratedCurrentA;
    QString source; // where the ratings come from, e.g. the maker's datasheet
    bool approximate = false; // see WireType::approximate
    QJsonObject extra;

    bool operator==(const PinPart &) const = default;
};

// A connector housing and the cavity parts made for it.
struct ConnectorPart {
    QString partNumber;
    QString manufacturer;
    QString family; // e.g. "Deutsch DT"
    QString description;
    Gender gender = Gender::None;
    QStringList cavityLabels; // one per cavity, in order
    QStringList terminals;    // compatible part numbers
    QStringList seals;
    QStringList plugs;
    QString contactSize; // the contact size every cavity takes, e.g. "16"; empty = not specified
    bool panelMount = false; // mounts through a panel (flange or jam nut): can be a bulkhead
    QString matingPart; // part number of a housing it mates with, e.g. "DT06-2S"; empty = unknown
    QString source; // where the data comes from
    bool approximate = false; // see WireType::approximate
    QJsonObject extra;
    // The wire side ends on a threaded stud (e.g. "M6 x 1.0") taking a ring lug, not a crimp
    // contact: a power feed-thru. Any wire size goes on it; the lug is chosen per wire.
    QString studThread;

    // Compatible part numbers of `kind`.
    const QStringList &parts(PinPartKind kind) const;
    bool operator==(const ConnectorPart &) const = default;
};

// A component in the parts library: what a Component starts from (its size, ports and
// mounting notes, with where they come from). Its ports carry no connectors.
struct ComponentPart {
    QString partNumber; // the key
    QString manufacturer;
    QString description;
    vehicle::Vec3 sizeMm;
    std::optional<double> flangeLengthMm;
    QString source; // where the size and ports come from: documents, pages, links
    bool sizeConfirmed = false;
    std::vector<ComponentPort> ports;
    QString mountingNotes;
    QJsonObject extra;

    bool operator==(const ComponentPart &) const = default;
};

struct Library {
    std::vector<WireType> wireTypes;
    std::vector<Sleeving> sleevings;
    std::vector<ConnectorPart> connectorParts;
    std::vector<PinPart> pinParts;
    std::vector<ComponentPart> componentParts;

    const WireType *wireType(const QString &id) const;
    const Sleeving *sleeving(const QString &id) const;
    // By part number; empty part numbers match nothing.
    const ConnectorPart *connectorPart(const QString &partNumber) const;
    const PinPart *pinPart(PinPartKind kind, const QString &partNumber) const;
    const ComponentPart *componentPart(const QString &partNumber) const;
    // Distinct sleeving families in catalog order.
    QStringList sleevingFamilies() const;
    bool isEmpty() const
    {
        return wireTypes.empty() && sleevings.empty() && connectorParts.empty() && pinParts.empty()
               && componentParts.empty();
    }
    bool operator==(const Library &) const = default;
};

struct Harness {
    HarnessInfo info;
    Settings settings;
    std::vector<Module> modules; // harness.json "modules"; empty = one harness, no modules
    std::vector<Component> components; // layout.json "components": parts added to the vehicle
    QDateTime createdAt; // UTC; invalid = set on first save
    std::vector<Connector> connectors;
    std::vector<Wire> wires;
    std::vector<Cable> cables; // cables.json
    std::vector<Splice> splices;
    std::vector<FreeEnd> freeEnds;
    std::vector<LayoutNode> layoutNodes;
    std::vector<LayoutSegment> layoutSegments;
    std::vector<LayoutAccessory> accessories; // layout.json "accessories"
    std::vector<Note> notes; // both canvases; layout.json and schematic.json hold their own
    Schematic schematic;
    Library library; // embedded library entries (library.json)
    std::vector<BomExtra> bomExtras; // bom.json
    QJsonObject extra; // unknown keys of harness.json
    // Container entries this version does not parse (from newer versions), kept
    // byte-for-byte.
    std::map<QString, QByteArray> otherEntries;

    bool operator==(const Harness &) const = default;
};

} // namespace tbh
