// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QSplitter>
#include <QSplitterHandle>
#include <QWidget>

#include <vector>

class QAction;
class QIcon;
class QLabel;
class QMenu;
class QTabWidget;
class QToolButton;
class QVBoxLayout;

namespace tbh::app {

class FoldablePanel;
class PanelSplitter;
class SideStrip;

// The panels beside the canvases, after Inkscape's dialog dock: each panel a tab, tabs on
// top, and at the tab row's right a menu and a fold arrow; optionally one more panel below
// the tabs (Status), with its own header, which folds to that header. Folded, the column is
// a narrow strip at the window edge with one entry per panel written along it; clicking one
// opens the column on that panel. A tab can be hidden (View menu) or opened in its own
// window, and returns to its tab when that window closes. In a QSplitter the column keeps
// its width while folded and gets it back when opened.
class PanelColumn : public QWidget
{
    Q_OBJECT

public:
    explicit PanelColumn(QWidget *parent = nullptr);

    void addPanel(QWidget *panel, const QString &title);
    // What the panel's tab and strip entry read, and the tab's icon (e.g. "Problems (52)"
    // with a warning icon). The View menu keeps the plain title.
    void setPanelLabel(QWidget *panel, const QString &label, const QIcon &icon);
    // The panel below the tabs; a click on the line above it folds or opens it.
    void setBottomPanel(FoldablePanel *panel);
    bool isFolded() const { return m_folded; }
    void setFolded(bool folded);
    // Opens the column on `panel` (raises its window if it has one; shows it if hidden).
    void showPanel(QWidget *panel);
    QWidget *currentPanel() const;
    // Show/hide action for each panel, for the View menu.
    QAction *toggleAction(QWidget *panel) const;
    void openInWindow(QWidget *panel);
    bool isInWindow(QWidget *panel) const;
    // Width the column opens to (the last width it had open).
    int openWidth() const { return m_openWidth; }
    void setOpenWidth(int width) { m_openWidth = width; }
    QMenu *menu() const { return m_menuPopup; }

signals:
    void foldedChanged(bool folded);

private:
    struct Panel {
        QWidget *widget = nullptr;
        QString title;
        QString label; // shown on the tab and strip; the title if empty
        SideStrip *strip = nullptr;
        QAction *toggle = nullptr;
        QWidget *window = nullptr; // its own window, when opened in one
    };
    Panel *find(QWidget *widget);
    const Panel *find(QWidget *widget) const;
    void dock(Panel &panel);   // into its tab, in panel order
    void undock(Panel &panel); // out of its tab
    void setPanelVisible(Panel &panel, bool visible);
    void syncStrips();
    void syncVisible();
    void fillMenu();

    QTabWidget *m_tabs;
    PanelSplitter *m_openArea; // the tabs over the bottom panel
    FoldablePanel *m_bottom = nullptr;
    SideStrip *m_bottomStrip = nullptr;
    QWidget *m_strip;
    QVBoxLayout *m_stripLayout;
    QToolButton *m_fold;
    QToolButton *m_menuButton;
    QMenu *m_menuPopup;
    std::vector<Panel> m_panels;
    bool m_folded = false;
    int m_openWidth = 360;
};

// A panel with a one-line header (fold arrow and title) above its contents; folded, only the
// header shows. Used for Problems along the bottom, whose title carries the counts. In a
// vertical QSplitter it keeps its height while folded and gets it back when opened.
class FoldablePanel : public QWidget
{
    Q_OBJECT

public:
    FoldablePanel(QWidget *content, const QString &title, QWidget *parent = nullptr);

    void setTitle(const QString &title);
    QString title() const;
    bool isFolded() const { return m_folded; }
    void setFolded(bool folded);
    int openHeight() const { return m_openHeight; }
    void setOpenHeight(int height) { m_openHeight = height; }
    QAction *toggleAction() const { return m_toggle; }

signals:
    void foldedChanged(bool folded);

private:
    QWidget *m_content;
    QToolButton *m_fold;
    QLabel *m_title;
    QAction *m_toggle;
    bool m_folded = false;
    int m_openHeight = 120;
};

// A splitter whose handles report a click (press and release without dragging), so a click
// on the line between the canvas and the panels folds or opens them, as in Inkscape.
class PanelSplitter : public QSplitter
{
    Q_OBJECT

public:
    using QSplitter::QSplitter;

signals:
    void handleClicked(int index);

protected:
    QSplitterHandle *createHandle() override;
};

} // namespace tbh::app
