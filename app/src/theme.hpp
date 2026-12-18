// ftpflow -- application-wide dark theme (modern professional tool look).
//
// A single entry point applies a cohesive dark look: a QPalette for native
// chrome (menus, scrollbars, tooltips, dialogs) plus a QSS stylesheet for
// widgets (panes, tables, buttons, inputs, docks). Kept in one file so the
// whole shell shares the same palette and can be themed later.
//
// Design tokens are split into three tiers:
//   * surfaces: window < panel < surface < field (a visible elevation ramp)
//   * semantics: accent / success / warning / danger
//   * geometry: one radius scale, one spacing rhythm, one type scale
// The QSS below maps those tokens onto widget states (hover / focus / active /
// disabled) so no widget ever falls back to unstyled native chrome.
#pragma once

#include <QtGui/QPalette>
#include <QtWidgets/QApplication>

#include <QString>

namespace ftpflow {

// ---- Surfaces (dark, low-chroma, layered) ---------------------------------
inline const char* kBg = "#15181c";          // window / deepest layer
inline const char* kPanel = "#1b1f24";       // title bar, docks, headers
inline const char* kSurface = "#22272e";     // raised cards, buttons, bars
inline const char* kSurfaceHi = "#2a313a";   // hover / active raised
inline const char* kField = "#191d22";       // inputs, table background
inline const char* kBorder = "#2b323a";      // hairline borders
inline const char* kBorderStrong = "#3b444e"; // emphasized dividers

// ---- Text / semantics -----------------------------------------------------
inline const char* kText = "#e6e9ee";        // primary text
inline const char* kMuted = "#8e98a5";       // secondary text
inline const char* kAccent = "#42b8d4";      // teal-cyan accent
inline const char* kAccentDim = "#2b7f95";   // dimmed accent (tracks, chips)
inline const char* kSelection = "#2b5d7d";   // selection highlight
inline const char* kHover = "#272e36";       // hover background
inline const char* kDanger = "#f08574";      // error / destructive
inline const char* kSuccess = "#4ec9a0";     // connected / done
inline const char* kWarning = "#e0b667";     // attention / partial

// Keep the legacy alias used by a few callers.
inline const char* kSelectionAlias = kSelection;

// Build the application palette.
inline QPalette darkPalette() {
    QPalette p;
    const QColor bg(kBg), text(kText), muted(kMuted), accent(kAccent),
        panel(kPanel), field(kField), border(kBorder), sel(kSelection),
        surface(kSurface);

    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, field);
    p.setColor(QPalette::AlternateBase, panel);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::Button, surface);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, QColor("#ffffff"));
    p.setColor(QPalette::Highlight, sel);
    p.setColor(QPalette::HighlightedText, QColor("#ffffff"));
    p.setColor(QPalette::ToolTipBase, surface);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Disabled, QPalette::Text, QColor("#626b76"));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#626b76"));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#626b76"));
    p.setColor(QPalette::Disabled, QPalette::PlaceholderText,
               QColor("#555d67"));

    p.setColor(QPalette::Mid, border);
    p.setColor(QPalette::Dark, QColor("#0f1114"));
    p.setColor(QPalette::Shadow, QColor("#000000"));
    return p;
}

// Global QSS stylesheet. Placeholders are supplied by the .arg() call at the
// bottom; keep their order in sync when adding new tokens.
inline QString darkStyleSheet() {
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

/* ---- Window chrome ---------------------------------------------------- */
QWidget#titleBar, QWidget#dialogTitleBar {
    background-color: %4;
    border-bottom: 1px solid %5;
}
QLabel#titleBarText {
    background: transparent;
    color: %8;
    font-size: 9.5pt;
    font-weight: 600;
    padding-left: 2px;
}
QToolButton#titleBarBtn {
    background: transparent;
    border: none;
    border-radius: 4px;
    margin: 0 1px;
}
QToolButton#titleBarBtn:hover { background-color: %11; }
QToolButton#titleBarBtn:pressed { background-color: %6; }
QToolButton#titleBarCloseBtn:hover { background-color: #c42b1c; }

/* ---- Top toolbar / account -------------------------------------------- */
QWidget#topToolbar {
    background-color: %4;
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
    background-color: %11;
    border: 1px solid %12;
}
QPushButton#iconBtn:pressed, QToolButton#iconBtn:pressed {
    background-color: %6;
}
QPushButton#iconBtn:focus, QToolButton#iconBtn:focus {
    border: 1px solid %9;
}
QPushButton#iconBtn:disabled, QToolButton#iconBtn:disabled {
    background-color: transparent;
    border: 1px solid transparent;
}
QPushButton#primaryBtn {
    background-color: %9;
    color: #0d1418;
    font-weight: 600;
    border: none;
    border-radius: 8px;
    padding: 6px;
    min-width: 34px;
}
QPushButton#primaryBtn:hover { background-color: #5fcbe4; }
QPushButton#primaryBtn:pressed { background-color: %13; }
QPushButton#primaryBtn:disabled {
    background-color: %11;
    color: #626b76;
}

/* ---- Pane headers / breadcrumb bars ------------------------------------ */
QLabel#paneTitle {
    background-color: transparent;
    color: %2;
    font-size: 9.5pt;
    font-weight: 600;
    padding: 2px 2px;
}
QWidget#paneHeader {
    background-color: %4;
    border: 1px solid %5;
    border-radius: 8px;
}
QWidget#addressBar {
    background-color: %3;
    border: 1px solid %5;
    border-radius: 8px;
}
QWidget#addressBar:focus-within { border: 1px solid %9; }
QToolButton#crumbBtn {
    background: transparent;
    border: none;
    border-radius: 6px;
    color: %8;
    padding: 3px 6px;
    font-size: 9.5pt;
}
QToolButton#crumbBtn:hover { background-color: %11; color: %2; }
QFrame#vline {
    background-color: %12;
    border: none;
    max-width: 1px;
    min-width: 1px;
}

/* ---- Tables ------------------------------------------------------------ */
QTableView, QTreeView, QListView, QListWidget {
    background-color: %3;
    alternate-background-color: %4;
    border: 1px solid %5;
    border-radius: 8px;
    gridline-color: %5;
    selection-background-color: %6;
    selection-color: #ffffff;
    outline: none;
}
QTableView::item, QTreeView::item, QListWidget::item {
    padding: 4px 8px;
    border: none;
}
QTableView::item:hover, QTreeView::item:hover, QListWidget::item:hover {
    background-color: %7;
}
QTableView::item:selected, QTreeView::item:selected, QListWidget::item:selected {
    background-color: %6;
    color: #ffffff;
}
QHeaderView::section {
    background-color: %4;
    color: %8;
    border: none;
    border-right: 1px solid %5;
    border-bottom: 1px solid %12;
    padding: 7px 10px;
    font-size: 9.5pt;
    font-weight: 600;
}
QHeaderView::section:hover { background-color: %11; color: %2; }

/* ---- Inputs ------------------------------------------------------------ */
QLineEdit, QComboBox, QSpinBox, QTextEdit, QPlainTextEdit {
    background-color: %3;
    border: 1px solid %5;
    border-radius: 8px;
    padding: 6px 10px;
    selection-background-color: %6;
    font-size: 9.5pt;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover {
    border: 1px solid %12;
}
QLineEdit:focus, QComboBox:focus, QSpinBox:focus,
QTextEdit:focus, QPlainTextEdit:focus {
    border: 1px solid %9;
}
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled {
    color: #626b76;
    background-color: %1;
}
QLineEdit[ftpflowInlineEdit="true"] {
    padding: 0 4px;
    border-radius: 4px;
}
QLineEdit#pathEdit {
    background: transparent;
    border: none;
    padding: 4px 6px;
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
    background-color: %11;
    border: 1px solid %12;
    border-radius: 8px;
    selection-background-color: %6;
    padding: 4px;
}

/* ---- Buttons ----------------------------------------------------------- */
QPushButton {
    background-color: %11;
    border: 1px solid %12;
    border-radius: 8px;
    padding: 6px 14px;
    font-size: 9.5pt;
}
QPushButton:hover { background-color: %7; border: 1px solid %13; }
QPushButton:pressed { background-color: %6; }
QPushButton:focus { border: 1px solid %9; }
QPushButton:disabled {
    color: #626b76;
    background-color: %1;
    border: 1px solid %5;
}
QPushButton[accent="true"] {
    background-color: %9;
    color: #0d1418;
    font-weight: 600;
    border: none;
}
QPushButton[accent="true"]:hover { background-color: #5fcbe4; }
QPushButton[danger="true"] {
    background-color: %10;
    color: #1a1a1a;
    font-weight: 600;
    border: none;
}
QPushButton#emergencyStopBtn {
    color: %10;
    font-weight: 600;
    border: 1px solid %10;
    background-color: transparent;
}
QPushButton#emergencyStopBtn:hover {
    background-color: %10;
    color: #1a1a1a;
}

/* ---- Menus ------------------------------------------------------------- */
QMenuBar { background-color: %4; border-bottom: 1px solid %5; }
QMenuBar::item:selected { background-color: %7; }
QMenu {
    background-color: %11;
    border: 1px solid %12;
    border-radius: 8px;
    padding: 5px;
}
QMenu::item { padding: 6px 26px 6px 22px; border-radius: 5px; }
QMenu::item:selected { background-color: %6; color: #ffffff; }
QMenu::item:disabled { color: #626b76; }
QMenu::separator { height: 1px; background-color: %12; margin: 5px 8px; }

/* ---- Tabs -------------------------------------------------------------- */
QTabWidget::pane {
    background-color: %3;
    border: 1px solid %5;
    border-top: none;
    border-bottom-left-radius: 8px;
    border-bottom-right-radius: 8px;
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
    background-color: %4;
    color: %2;
    font-weight: 600;
    border-bottom: 2px solid %9;
}
QTabBar::tab:last {
    padding: 7px 9px;
    margin-left: 6px;
    background: transparent;
    color: %2;
    border-bottom: 2px solid transparent;
}
QTabBar::tab:last:hover { background-color: %7; }
QToolButton#tabCloseBtn {
    background: transparent;
    border: none;
    border-radius: 4px;
    padding: 2px;
}
QToolButton#tabCloseBtn:hover { background-color: %12; }

/* ---- Dock -------------------------------------------------------------- */
QDockWidget { titlebar-close-icon: none; titlebar-normal-icon: none; }
QDockWidget::title {
    background-color: %4;
    padding: 6px;
    border-bottom: 1px solid %5;
    font-weight: 600;
}
QWidget#dockTitleBar { background-color: %4; border-bottom: 1px solid %5; }
QToolButton#dockCloseBtn {
    background: transparent;
    border: none;
    border-radius: 5px;
    margin: 2px;
}
QToolButton#dockCloseBtn:hover { background-color: #c42b1c; }
QWidget#dockBar { background-color: %4; }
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
    background-color: %11;
    border: 1px solid %12;
    color: %2;
    font-weight: 600;
}

/* ---- Status bar -------------------------------------------------------- */
QStatusBar {
    background-color: %4;
    border-top: 1px solid %5;
    color: %8;
    font-size: 9pt;
}
QStatusBar QLabel { color: %8; background: transparent; }
QLabel#transferStatLabel { color: %9; font-weight: 600; }
QToolTip {
    background-color: %11;
    color: %2;
    border: 1px solid %12;
    border-radius: 6px;
    padding: 5px 8px;
    font-size: 9pt;
}
QSplitter::handle { background-color: %5; }
QSplitter::handle:hover { background-color: %9; }

/* ---- Scrollbars -------------------------------------------------------- */
QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 0;
}
QScrollBar::handle:vertical {
    background: %12;
    border-radius: 5px;
    min-height: 28px;
    margin: 2px;
}
QScrollBar::handle:vertical:hover { background: #55606c; }
QScrollBar:horizontal {
    background: transparent;
    height: 10px;
    margin: 0;
}
QScrollBar::handle:horizontal {
    background: %12;
    border-radius: 5px;
    min-width: 28px;
    margin: 2px;
}
QScrollBar::handle:horizontal:hover { background: #55606c; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

/* ---- Progress / checks ------------------------------------------------- */
QProgressBar {
    background-color: %3;
    border: 1px solid %5;
    border-radius: 6px;
    text-align: center;
    color: %2;
    font-size: 9pt;
}
QProgressBar::chunk { background-color: %9; border-radius: 5px; }
QCheckBox, QRadioButton { color: %2; spacing: 7px; }
QCheckBox::indicator, QRadioButton::indicator {
    width: 16px; height: 16px;
    background-color: %3;
    border: 1px solid %12;
    border-radius: 4px;
}
QCheckBox::indicator:hover, QRadioButton::indicator:hover {
    border: 1px solid %9;
}
QCheckBox::indicator:checked, QRadioButton::indicator:checked {
    background-color: %9;
    border: 1px solid %9;
}
)QSS")
        .arg(kBg, kText, kField, kPanel, kBorder, kSelection, kHover,
             kMuted, kAccent, kDanger, kSurface, kBorderStrong, kAccentDim);
}

// Apply the dark theme to the running application.
inline void applyDarkTheme(QApplication& app) {
    app.setPalette(darkPalette());
    app.setStyleSheet(darkStyleSheet());
}

}  // namespace ftpflow
