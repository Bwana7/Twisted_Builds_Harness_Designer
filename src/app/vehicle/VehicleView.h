// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "vehicle/SoftRenderer.h"
#include "vehicle/VehicleLibrary.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;
class QToolButton;

namespace tbh::app {

class Document;

// The Vehicle tab of the layout: the factory body of the vehicle the harness is for, drawn
// in 3D on the CPU (SoftRenderer), as reference for where things go. The package is chosen
// per harness file (HarnessInfo::vehiclePackage, undoable) and never edited here.
// Drag to turn the view, Shift-drag or right-drag to pan, wheel to zoom, double-click to fit.
class VehicleView : public QWidget
{
    Q_OBJECT

public:
    enum class Preset { Front, Side, Top, Iso };
    // Shown at first: everything but the reference points.
    enum Layer { Body = 1, Parts = 2, Looms = 4, Connectors = 8, Points = 16, AllLayers = 31 };
    enum class Section { None, Across, Lengthwise, Height }; // planes normal to x, y, z

    explicit VehicleView(Document *document, QWidget *parent = nullptr);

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

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void syncFromHarness();
    void choosePackage(int index);
    void refreshBanner();
    QRect canvasRect() const;

    Document *m_document;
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
    int m_layers = AllLayers & ~Points; // point names crowd the view: on request
    // Camera: orbit around the target.
    QVector3D m_target;
    float m_distance = 6000;
    float m_yaw = -2.356f;
    float m_pitch = 0.5f;
    QPoint m_lastMouse;
    bool m_panning = false;
};

} // namespace tbh::app
