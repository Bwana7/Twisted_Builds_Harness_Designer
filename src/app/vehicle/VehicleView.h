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
// The new harness goes in on top of the body: its layout points (connectors, splices,
// branch points) are placed on body panels, factory components or factory connections, and
// its segments routed through points between them (LayoutNode::vehiclePos,
// LayoutSegment::vehiclePath). Routed lengths can be set as the segments' lengths, and a
// segment that goes through a panel needs a bulkhead or a grommet there (calc::panelCrossings).
class VehicleView : public QWidget
{
    Q_OBJECT

public:
    enum class Preset { Front, Side, Top, Iso };
    // Shown at first: everything but the reference points.
    enum Layer { Body = 1, Parts = 2, Looms = 4, Connectors = 8, Points = 16, NewHarness = 32, AllLayers = 63 };
    enum class Section { None, Across, Lengthwise, Height }; // planes normal to x, y, z
    // What a click does: select a layout point or segment; place the selected point; add a
    // route point to the selected segment. Dragging turns the view with every tool.
    enum class Tool { Select, Place, Route };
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
    // Where a point (mm) shows on the canvas (below the bars), if in front of the camera.
    std::optional<QPointF> toCanvas(const vehicle::Vec3 &mm) const;
    // What is under `pos` on the canvas: a factory connection there (snapped to it), else the
    // nearest body panel or factory component, stood off by kStandoffMm. Hidden layers and
    // the cut-away part are skipped.
    std::optional<vehicle::Vec3> surfaceAt(const QPointF &pos) const;
    // A click at `pos` with the current tool, as one undo step where it changes the harness.
    // False if nothing changed or was selected; statusMessage() says why.
    bool clickAt(const QPointF &pos);
    // Takes the selected point out of the vehicle, or clears the selected segment's route.
    void clearSelected();
    // Marks a grommet wherever the selected segment goes through a body panel.
    void markGrommets();
    // Sets each routed segment's length (the selected ones, else all) to its route's length.
    void lengthsFromRoutes();

signals:
    // After the harness names another package, or the packages are reloaded; null = none.
    void packageChanged(const tbh::vehicle::Package *package);
    void statusMessage(const QString &message);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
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
};

} // namespace tbh::app
