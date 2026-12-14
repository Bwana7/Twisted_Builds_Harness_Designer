// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/Harness.h"
#include "vehicle/SoftRenderer.h"
#include "vehicle/VehicleLibrary.h"

#include <QWidget>

#include <optional>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QUndoCommand;
class QSlider;
class QToolButton;

namespace tbh::app {

class Document;
class SelectionModel;

// The Vehicle tab of the layout: the factory body of the vehicle the harness is for, drawn
// in 3D on the CPU (SoftRenderer), as reference for where things go. The package is chosen
// per harness file (HarnessInfo::vehiclePackage, undoable) and never edited here.
// Drag to turn the view, Shift-drag or right-drag to pan, wheel to zoom, double-click to fit.
//
// The new harness goes in on top of the body: the components being added (Harness::
// components, boxes carrying their connectors) and the layout points (connectors, splices,
// leads, branch points) are placed on body panels, factory components or factory
// connections, and segments routed through points between them (LayoutNode::vehiclePos,
// LayoutSegment::vehiclePath). Routed lengths can be set as the segments' lengths, and a
// segment that goes through a panel needs a bulkhead or a grommet there (calc::panelCrossings).
// A list beside the view holds the components and what is not in the vehicle yet.
class VehicleView : public QWidget
{
    Q_OBJECT

public:
    enum class Preset { Front, Side, Top, Iso };
    // Shown at first: everything but the reference points.
    enum Layer {
        Body = 1,
        Parts = 2,
        Looms = 4,
        Connectors = 8,
        Points = 16,
        NewHarness = 32,
        Skin = 64, // the outside of the body, for its shape: never clicked on or crossed
        AllLayers = 127
    };
    enum class Section { None, Across, Lengthwise, Height }; // planes normal to x, y, z
    // What a click does: select a layout point or segment; place the selected point; add a
    // route point to the selected segment; fix a mount for the selected segment to the body
    // where clicked. Dragging turns the view with every tool.
    enum class Tool { Select, Place, Route, Mount };
    // How far a placed point stands off the surface clicked, toward the camera: about a
    // loom's radius plus its clip. A drawing default, not a vehicle dimension.
    static constexpr double kStandoffMm = 10;

    VehicleView(Document *document, SelectionModel *selection, QWidget *parent = nullptr);
    ~VehicleView() override;

    // The package the harness names, or null (none chosen, or not installed).
    const vehicle::Package *package() const;
    void reloadPackages();
    void setPreset(Preset preset);
    void fit();
    void setLayers(int layers);
    int layers() const { return m_layers; }
    // `fraction` 0..1 of the way along the axis through the package's bounds; the far side
    // (larger coordinate) is cut away.
    void setSection(Section section, double fraction);
    void setSeeThrough(bool on);
    // The frame at `size` as drawn on screen.
    QImage render(const QSize &size);

    void setTool(Tool tool);
    Tool tool() const { return m_tool; }
    // Where a point (mm) shows on the canvas (below the bars, left of the list), if in front
    // of the camera.
    std::optional<QPointF> toCanvas(const vehicle::Vec3 &mm) const;
    // What is under `pos` on the canvas: a factory connection there (snapped to it), else the
    // nearest body panel or factory component, stood off by kStandoffMm. Hidden layers and
    // the cut-away part are skipped.
    std::optional<vehicle::Vec3> surfaceAt(const QPointF &pos) const;
    // A click at `pos` with the current tool, as one undo step where it changes the harness.
    // Place puts the selected component (with its connectors) or layout point there; if it
    // was in the "Not in the vehicle yet" list, the next one there is selected. False if
    // nothing changed or was selected; statusMessage() says why.
    bool clickAt(const QPointF &pos);
    // Takes the selected component or point out of the vehicle, or clears the selected
    // segment's route.
    void clearSelected();
    // Marks a grommet wherever the selected segment goes through a body panel.
    void markGrommets();
    // Marks a grommet where the segment goes through that panel.
    void markGrommet(const QString &segmentId, const QString &panelId);
    // Sets each routed segment's length (the selected ones, else all) to its route's length.
    void lengthsFromRoutes();
    // Routes the selected segments (else all placed ones) along the body panels, through
    // their mounts (EditOps::autoRouteSegments).
    void routeAlongPanels();
    // Adds mounts on the selected routed segments (else all) at no more than the harness's
    // maximum support spacing (EditOps::suggestMounts).
    void suggestMounts();
    // Components: add (dialog), edit the selected one (dialog), turn it 90 degrees where it
    // mounts, remove it (its connectors stay where they are).
    void addComponent();
    void editComponent();
    void turnComponent();
    void removeComponent();
    // Keeps a component part in the user's parts library (replacing one of the same number).
    void saveComponentPart(const tbh::ComponentPart &part);
    // The right-click menu for what is at `pos` (it is selected first). The caller owns it.
    QMenu *contextMenuFor(const QPointF &pos);
    // Drags the route handle at `from` (a mount, a route pin or a route point, in canvas
    // coordinates) over the body to `to`, as the Select tool does with the mouse: the handle
    // moves there and the segment's route settles through it. False if nothing to drag is at
    // `from` or no body is at `to`.
    bool dragRouteHandle(const QPointF &from, const QPointF &to);

signals:
    // After the harness names another package, or the packages are reloaded; null = none.
    void packageChanged(const tbh::vehicle::Package *package);
    void statusMessage(const QString &message);
    // Insert Bulkhead on the segment, where its route goes through that panel (empty: the
    // first panel it goes through, if any).
    void insertBulkheadRequested(const QString &segmentId, const QString &panelId);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    // What a click lands on: the surface point, its normal toward the camera, and its name.
    struct Hit
    {
        vehicle::Vec3 at;
        vehicle::Vec3 normal;
        QString what;
        bool site = false; // a factory connection: exactly there
    };
    std::optional<Hit> hitAt(const QPointF &pos, const QString &skipComponent = {}) const;
    QString componentAt(const QPointF &pos) const;
    // The segment and panel of the panel-crossing marker at `pos`.
    std::optional<std::pair<QString, QString>> crossingAt(const QPointF &pos) const;
    const Component *selectedComponent() const;
    const Component *componentHolding(const QString &connectorId) const;
    // The macro step that puts `component` (placed) in, its connectors moved onto it.
    QUndoCommand *componentCommand(const Component &component, const QString &text);
    bool placeComponent(Component component, const QPointF &pos); // a copy: the model changes under it
    void scheduleListRefresh();
    void refreshLists();
    void syncListsToSelection();
    void selectListItem(QListWidgetItem *item);
    // The list key ("c:<id>" component, "n:<id>" layout point) for the selection, and the
    // one after it in the "Not in the vehicle yet" list.
    QString selectionKey() const;
    QString unplacedAfter(const QString &key) const;
    void selectKey(const QString &key);
    void syncFromHarness();
    void choosePackage(int index);
    void refreshBanner();
    QRect canvasRect() const;
    QVector3D eyePosition() const;
    QMatrix4x4 viewProjection(const QSize &size) const;
    std::optional<QVector4D> sectionPlane() const; // keeps a.p + d <= 0
    bool keptByCut(const QVector3D &p) const;
    std::pair<QVector3D, QVector3D> rayAt(const QPointF &pos) const; // origin, unit direction
    std::optional<QPointF> toScreen(const QVector3D &p, const QSize &size) const;
    QString layoutNodeAt(const QPointF &pos) const;
    QString layoutSegmentAt(const QPointF &pos) const;
    // The layout point the selection stands for: a layout point, or the point of a connector,
    // splice or lead. Null with the reason in `why`.
    const LayoutNode *selectedNode(QString *why) const;
    const LayoutSegment *selectedSegment(QString *why) const;
    QString nodeName(const LayoutNode &node) const;
    QString segmentName(const LayoutSegment &segment) const;
    void drawHarness(const vehicle::Package &package);
    void labelHarness(QPainter &painter);
    // A handle on a route that can be dragged over the body: a mount or route pin, or a route
    // point of the segment (LayoutSegment::vehiclePath).
    struct RouteHandle
    {
        QString accessoryId; // a mount or pin
        QString segmentId;
        int pathIndex = -1;  // a route point, when no accessory
        // The run itself, between two of its points (none of the above): grabbed between
        // run point insertAfter and the next (the run is node A, the route points, node B),
        // grabAlongMm along it.
        int insertAfter = -1;
        double grabAlongMm = 0;
        bool valid() const { return !segmentId.isEmpty(); }
    };
    RouteHandle routeHandleAt(const QPointF &pos) const;
    // Where the dragged handle lands for a mouse at `pos`: on the body, held off by the
    // segment's standoff.
    std::optional<vehicle::Vec3> dragTarget(const QPointF &pos) const;
    // Drops m_handle at m_dragTo: a mount or pin moves there, a router route point becomes a
    // pin there, a hand-placed route point just moves; the router's route settles again. One
    // undo step.
    void dropRouteHandle();
    // Pushes `command` and, in the same undo step, settles again the router's routes of the
    // segments whose ends it moved (EditOps::resettleAround).
    void pushArranged(QUndoCommand *command);

    Document *m_document;
    SelectionModel *m_selection;
    std::vector<vehicleLibrary::Entry> m_entries;
    QStringList m_warnings;
    int m_current = -1; // index in m_entries
    SoftRenderer m_renderer;
    QComboBox *m_vehicle;
    QComboBox *m_section;
    QSlider *m_sectionAt;
    QCheckBox *m_seeThrough;
    QToolButton *m_show;
    QLabel *m_banner;
    QWidget *m_bar;
    QWidget *m_harnessBar;
    QWidget *m_canvasArea; // where the frame is drawn: no input of its own
    QWidget *m_side;
    QListWidget *m_componentList;
    QLabel *m_unplacedTitle;
    QListWidget *m_unplaced;
    bool m_listPending = false;
    bool m_syncingLists = false;
    QButtonGroup *m_tools;
    Tool m_tool = Tool::Select;
    int m_layers = AllLayers & ~Points; // point names crowd the view: on request
    // Camera: orbit around the target.
    QVector3D m_target;
    float m_distance = 6000;
    float m_yaw = -2.356f;
    float m_pitch = 0.5f;
    QPoint m_lastMouse;
    QPoint m_pressPos;
    bool m_panning = false;
    bool m_dragged = false;
    RouteHandle m_handle;                  // pressed on with the Select tool
    std::optional<vehicle::Vec3> m_dragTo; // where it is being dragged to
};

} // namespace tbh::app
