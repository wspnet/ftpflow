// ftpflow -- application-wide light theme (clean card-based workbench).
//
// A single entry point applies a cohesive light look: a QPalette for native
// chrome (menus, scrollbars, tooltips, dialogs) plus a QSS stylesheet for
// widgets (panes, tables, buttons, inputs, docks). Kept in one file so the
// whole shell shares the same palette and the visual language stays uniform.
//
// Design tokens, matching the approved UI concept:
//   * surfaces: white window, pale-grey cards, hairline borders
//   * semantics: green brand/success, blue interaction/selection, red danger
//   * geometry: one radius scale (12px cards / 8px controls), one spacing
//     rhythm, one type scale (10pt body / 9pt meta)
// The QSS maps those tokens onto widget states (hover / focus / active /
// disabled) so no widget falls back to unstyled native chrome.
#pragma once

#include <QtGui/QPalette>
#include <QtWidgets/QApplication>

#include <QString>

namespace ftpflow {

// ---- Surfaces (light, low-chroma, card-based) ------------------------------
inline const char* kBg = "#ffffff";          // window / page
inline const char* kPanel = "#f7f9fc";       // cards, title bar, docks
inline const char* kSurface = "#ffffff";     // raised controls, buttons
inline const char* kSurfaceHi = "#eff4f9";   // hover / active raised
inline const char* kField = "#ffffff";       // inputs, table background
inline const char* kBorder = "#e5eaf0";      // hairline borders
inline const char* kBorderStrong = "#d5dee8"; // emphasized dividers

// ---- Text / semantics -----------------------------------------------------
inline const char* kText = "#1f2a37";        // primary text
inline const char* kMuted = "#8b97a6";       // secondary text
inline const char* kAccent = "#00a870";      // green brand / success / progress
inline const char* kAccentDim = "#e8f7f0";   // pale green chips / badges
inline const char* kSelection = "#e9f2ff";   // pale blue selection
inline const char* kHover = "#eff4f9";       // hover background
inline const char* kDanger = "#e5534b";      // error / destructive
inline const char* kSuccess = "#00a870";     // connected / done
inline const char* kWarning = "#d9932b";     // attention / partial
inline const char* kBlue = "#2f7cf6";        // interaction / connect / stop

// Keep the legacy alias used by a few callers.
inline const char* kSelectionAlias = kSelection;

// Build the application palette.
inline QPalette appPalette() {
    QPalette p;
    const QColor bg(kBg), text(kText), muted(kMuted), accent(kAccent),
        panel(kPanel), field(kField), border(kBorder), sel(kSelection),
        surface(kSurface), blue(kBlue);

    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, field);
    p.setColor(QPalette::AlternateBase, panel);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::Button, surface);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, QColor("#ffffff"));
    p.setColor(QPalette::Highlight, blue);
    p.setColor(QPalette::HighlightedText, QColor("#ffffff"));
    p.setColor(QPalette::ToolTipBase, surface);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Link, blue);
    p.setColor(QPalette::Disabled, QPalette::Text, QColor("#aeb7c2"));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#aeb7c2"));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#aeb7c2"));
    p.setColor(QPalette::Disabled, QPalette::PlaceholderText,
               QColor("#c2cad3"));

    p.setColor(QPalette::Mid, border);
    p.setColor(QPalette::Dark, QColor("#c9d3de"));
    p.setColor(QPalette::Shadow, QColor("#d8e0e8"));
    return p;
}

// Global QSS stylesheet. Placeholders are supplied by the .arg() call at the
// bottom; keep their order in sync when adding new tokens.
// %1 bg  %2 text  %3 field  %4 panel  %5 border  %6 selection  %7 hover
// %8 muted  %9 accent(green)  %10 danger  %11 surface  %12 borderStrong
// %13 blue
inline QString appStyleSheet() {
    return QStringLiteral(R"QSS(
QWidget {
    background-color: %1;
    color: %2;
    font-family: "Segoe UI", "Microsoft YaHei", sans-serif;
    font-size: 10pt;
}
QMainWindow, QDialog {
    background-color: %1;
}

/* ---- Window chrome ----------------------------------------------------- */
QWidget#titleBar, QWidget#dialogTitleBar {
    background-color: %1;
    border-bottom: 1px solid %5;
}
QLabel#titleBarText {
    background: transparent;
    color: %2;
    font-size: 10.5pt;
    font-weight: 600;
    padding-left: 2px;
}
QLabel#statusBadge {
    background-color: #e8f7f0;
    color: %9;
    border: 1px solid #cdebdc;
    border-radius: 11px;
    padding: 3px 11px;
    font-size: 9pt;
    font-weight: 600;
}
QToolButton#titleBarBtn {
    background: transparent;
    border: none;
    border-radius: 4px;
    margin: 0 1px;
}
QToolButton#titleBarBtn:hover { background-color: %7; }
QToolButton#titleBarBtn:pressed { background-color: %12; }
QToolButton#titleBarCloseBtn:hover { background-color: #e5534b; }

/* ---- Top toolbar / account -------------------------------------------- */
QWidget#topToolbar {
    background-color: %1;
    border-bottom: 1px solid %5;
}
QToolButton#accountBtn {
    background: transparent;
    border: none;
    border-radius: 8px;
    color: %8;
    padding: 4px 10px;
    font-size: 9.5pt;
}
QToolButton#accountBtn:hover { background-color: %7; color: %2; }
QToolButton#accountBtn::menu-indicator { image: none; }
QWidget#accountMenuHeader { background: transparent; }
QLabel#accountMenuName {
    background: transparent;
    color: %2;
    font-size: 11pt;
    font-weight: 600;
}
QLabel#accountMenuBadge {
    background: transparent;
    color: %9;
    font-size: 9pt;
}

/* ---- Icon buttons (square, borderless, crisp linear glyphs) -------------- */
QPushButton#iconBtn, QToolButton#iconBtn {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 8px;
    padding: 0;
    min-width: 30px;
    max-width: 30px;
    min-height: 30px;
    max-height: 30px;
}
QPushButton#iconBtn:hover, QToolButton#iconBtn:hover {
    background-color: %7;
    border: 1px solid %5;
}
QPushButton#iconBtn:pressed, QToolButton#iconBtn:pressed {
    background-color: %12;
}
QPushButton#iconBtn:focus, QToolButton#iconBtn:focus {
    border: 1px solid %13;
}
QPushButton#iconBtn:disabled, QToolButton#iconBtn:disabled {
    background-color: transparent;
    border: 1px solid transparent;
}

/* Blue outlined accent action (the concept's "连接站点" button). */
QPushButton#primaryBtn {
    background-color: #eff6ff;
    color: %13;
    font-weight: 600;
    border: 1px solid #a9c9fb;
    border-radius: 8px;
    padding: 6px;
    min-width: 34px;
}
QPushButton#primaryBtn:hover { background-color: #dceaff; border: 1px solid %13; }
QPushButton#primaryBtn:pressed { background-color: #c8ddfc; }
QPushButton#primaryBtn:disabled {
    background-color: %4;
    color: #aeb7c2;
    border: 1px solid %5;
}

/* ---- Pane cards / breadcrumb bars -------------------------------------- */
QWidget#paneCard {
    background-color: %4;
    border: 1px solid %5;
    border-radius: 12px;
}
QLabel#paneTitle {
    background-color: transparent;
    color: %2;
    font-size: 9.5pt;
    font-weight: 600;
    padding: 2px 2px;
}
QWidget#paneHeader {
    background-color: %1;
    border: 1px solid %5;
    border-radius: 10px;
}
QWidget#addressBar {
    background-color: %4;
    border: 1px solid %5;
    border-radius: 10px;
}
QWidget#addressBar:focus-within { border: 1px solid #a9c9fb; }
QToolButton#crumbBtn {
    background: transparent;
    border: none;
    border-radius: 6px;
    color: %8;
    padding: 3px 6px;
    font-size: 9.5pt;
}
QToolButton#crumbBtn:hover { background-color: %7; color: %13; }
QFrame#vline {
    background-color: %12;
    border: none;
    max-width: 1px;
    min-width: 1px;
}

/* ---- Tables (inside cards: borderless, airy rows) ---------------------- */
QTableView, QTreeView, QListView, QListWidget {
    background-color: %1;
    alternate-background-color: %4;
    border: none;
    border-radius: 8px;
    gridline-color: transparent;
    selection-background-color: %6;
    selection-color: %2;
    outline: none;
}
QTableView::item, QTreeView::item, QListWidget::item {
    padding: 6px 10px;
    border: none;
}
QTableView::item:hover, QTreeView::item:hover, QListWidget::item:hover {
    background-color: %7;
}
QTableView::item:selected, QTreeView::item:selected, QListWidget::item:selected {
    background-color: %6;
    color: %2;
    border-left: 3px solid %13;
}
QHeaderView::section {
    background-color: transparent;
    color: %8;
    border: none;
    border-bottom: 1px solid %5;
    padding: 9px 10px;
    font-size: 9pt;
    font-weight: 600;
}
QHeaderView::section:hover { background-color: %7; color: %2; }

/* ---- Inputs ------------------------------------------------------------ */
QLineEdit, QComboBox, QSpinBox, QTextEdit, QPlainTextEdit {
    background-color: %1;
    border: 1px solid %12;
    border-radius: 8px;
    padding: 6px 10px;
    selection-background-color: #cfe0ff;
    font-size: 9.5pt;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover {
    border: 1px solid #a9c9fb;
}
QLineEdit:focus, QComboBox:focus, QSpinBox:focus,
QTextEdit:focus, QPlainTextEdit:focus {
    border: 1px solid %13;
}
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled {
    color: #aeb7c2;
    background-color: %4;
}
QLineEdit[ftpflowInlineEdit="true"] {
    padding: 0 4px;
    border-radius: 4px;
}
QLineEdit#pathEdit {
    background: transparent;
    border: none;
    padding: 4px 6px;
    color: %2;
}
QLineEdit#pathEdit:focus, QLineEdit#pathEdit:hover { border: none; }
QLineEdit[readOnly="true"] {
    background-color: transparent;
    color: %8;
    border: 1px solid transparent;
}
QComboBox::drop-down, QSpinBox::up-button, QSpinBox::down-button {
    border: none;
    width: 16px;
}
QComboBox QAbstractItemView {
    background-color: %1;
    border: 1px solid %12;
    border-radius: 8px;
    selection-background-color: %6;
    selection-color: %2;
    padding: 4px;
}

/* ---- Buttons ----------------------------------------------------------- */
QPushButton {
    background-color: %1;
    border: 1px solid %12;
    border-radius: 8px;
    padding: 6px 14px;
    font-size: 9.5pt;
    color: %2;
}
QPushButton:hover { background-color: %7; border: 1px solid #a9c9fb; }
QPushButton:pressed { background-color: #dceaff; }
QPushButton:focus { border: 1px solid %13; }
QPushButton:disabled {
    color: #aeb7c2;
    background-color: %4;
    border: 1px solid %5;
}
QPushButton[accent="true"] {
    background-color: %9;
    color: #ffffff;
    font-weight: 600;
    border: none;
}
QPushButton[accent="true"]:hover { background-color: #009464; }
QPushButton[danger="true"] {
    background-color: %10;
    color: #ffffff;
    font-weight: 600;
    border: none;
}
QPushButton#emergencyStopBtn {
    color: %10;
    font-weight: 600;
    border: 1px solid #f3c4c1;
    background-color: #fff6f5;
}
QPushButton#emergencyStopBtn:hover {
    background-color: %10;
    color: #ffffff;
}

/* ---- Menus ------------------------------------------------------------- */
QMenuBar { background-color: %1; border-bottom: 1px solid %5; }
QMenuBar::item:selected { background-color: %7; }
QMenu {
    background-color: %1;
    border: 1px solid %12;
    border-radius: 10px;
    padding: 5px;
}
QMenu::item { padding: 6px 26px 6px 22px; border-radius: 5px; color: %2; }
QMenu::item:selected { background-color: %6; color: %13; }
QMenu::item:disabled { color: #aeb7c2; }
QMenu::separator { height: 1px; background-color: %5; margin: 5px 8px; }

/* ---- Tabs -------------------------------------------------------------- */
QTabWidget::pane {
    background-color: %1;
    border: none;
    top: -1px;
}
QTabBar { background: transparent; border: none; }
QTabBar::tab {
    background: transparent;
    color: %8;
    border: none;
    border-bottom: 2px solid transparent;
    border-radius: 0;
    padding: 7px 14px;
    margin-right: 2px;
    font-size: 9.5pt;
}
QTabBar::tab:hover:!selected { background-color: %7; color: %2; }
QTabBar::tab:selected {
    background-color: transparent;
    color: %13;
    font-weight: 600;
    border-bottom: 2px solid %13;
}
QTabBar::tab:last {
    padding: 7px 9px;
    margin-left: 6px;
    background: transparent;
    color: %8;
    border-bottom: 2px solid transparent;
}
QTabBar::tab:last:hover { background-color: %7; color: %13; }
QToolButton#tabCloseBtn {
    background: transparent;
    border: none;
    border-radius: 4px;
    padding: 2px;
}
QToolButton#tabCloseBtn:hover { background-color: %7; }

/* ---- Dock / queue ------------------------------------------------------ */
QDockWidget { titlebar-close-icon: none; titlebar-normal-icon: none; }
QDockWidget::title {
    background-color: %1;
    padding: 6px;
    border-bottom: 1px solid %5;
    font-weight: 600;
}
QWidget#dockTitleBar { background-color: %1; border-bottom: 1px solid %5; }
QToolButton#dockCloseBtn {
    background: transparent;
    border: none;
    border-radius: 5px;
    margin: 2px;
}
QToolButton#dockCloseBtn:hover { background-color: %7; }
QWidget#dockBar { background-color: %1; border-top: 1px solid %5; }
QLabel#dockHint {
    background: transparent;
    color: %8;
    font-size: 9pt;
    padding: 0 2px;
}
QPushButton#segBtn {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 4px 10px;
    font-size: 9pt;
    color: %8;
}
QPushButton#segBtn:hover { background-color: %7; color: %2; }
QPushButton#segBtn:checked {
    background-color: %6;
    border: 1px solid #c5dcff;
    color: %13;
    font-weight: 600;
}

/* ---- Status bar -------------------------------------------------------- */
QStatusBar {
    background-color: %1;
    border-top: 1px solid %5;
    color: %8;
    font-size: 9pt;
}
QStatusBar QLabel { color: %8; background: transparent; }
QLabel#transferStatLabel { color: %9; font-weight: 600; }
QToolTip {
    background-color: %1;
    color: %2;
    border: 1px solid %12;
    border-radius: 8px;
    padding: 5px 8px;
    font-size: 9pt;
}
QSplitter::handle { background-color: transparent; }
QSplitter::handle:hover { background-color: #c5dcff; }

/* ---- Scrollbars -------------------------------------------------------- */
QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 0;
}
QScrollBar::handle:vertical {
    background: #d5dee8;
    border-radius: 5px;
    min-height: 28px;
    margin: 2px;
}
QScrollBar::handle:vertical:hover { background: #b9c6d4; }
QScrollBar:horizontal {
    background: transparent;
    height: 10px;
    margin: 0;
}
QScrollBar::handle:horizontal {
    background: #d5dee8;
    border-radius: 5px;
    min-width: 28px;
    margin: 2px;
}
QScrollBar::handle:horizontal:hover { background: #b9c6d4; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

/* ---- Progress / checks ------------------------------------------------- */
QProgressBar {
    background-color: %4;
    border: 1px solid %5;
    border-radius: 6px;
    text-align: center;
    color: %2;
    font-size: 9pt;
}
QProgressBar::chunk { background-color: %9; border-radius: 5px; }
QProgressBar#queueProgressBar { border: none; background-color: #e3ecf5; }
QProgressBar#queueProgressBar::chunk { background-color: %9; border-radius: 6px; }
QCheckBox, QRadioButton { color: %2; spacing: 7px; }
QCheckBox::indicator, QRadioButton::indicator {
    width: 16px; height: 16px;
    background-color: %1;
    border: 1px solid %12;
    border-radius: 4px;
}
QCheckBox::indicator:hover, QRadioButton::indicator:hover {
    border: 1px solid %13;
}
QCheckBox::indicator:checked, QRadioButton::indicator:checked {
    background-color: %9;
    border: 1px solid %9;
}
)QSS")
        .arg(kBg, kText, kField, kPanel, kBorder, kSelection, kHover,
             kMuted, kAccent, kDanger, kSurface, kBorderStrong, kBlue);
}

// Apply the light theme to the running application.
inline void applyAppTheme(QApplication& app) {
    app.setPalette(appPalette());
    app.setStyleSheet(appStyleSheet());
}

}  // namespace ftpflow
