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
inline const char* kPanel = "#f1f5fa";       // cards, title bar, docks
inline const char* kSurface = "#ffffff";     // raised controls, buttons
inline const char* kSurfaceHi = "#e8f1f9";   // hover / active raised
inline const char* kField = "#ffffff";       // inputs, table background
inline const char* kBorder = "#e0e7f0";      // hairline borders
inline const char* kBorderStrong = "#c4d0dd"; // emphasized dividers

// ---- Text / semantics -----------------------------------------------------
inline const char* kText = "#1f2a37";        // primary text
inline const char* kMuted = "#4a5a6a";       // secondary text (readable on white)
inline const char* kAccent = "#00a870";      // green brand / success / progress
inline const char* kAccentDim = "#e8f7f0";   // pale green chips / badges
inline const char* kSelection = "#e4efff";   // pale blue selection
inline const char* kHover = "#eef4fa";       // hover background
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
    p.setColor(QPalette::Disabled, QPalette::Text, QColor("#9aa6b3"));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#9aa6b3"));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#9aa6b3"));
    p.setColor(QPalette::Disabled, QPalette::PlaceholderText,
               QColor("#aeb9c5"));

    p.setColor(QPalette::Mid, border);
    p.setColor(QPalette::Dark, QColor("#c9d3de"));
    p.setColor(QPalette::Shadow, QColor("#d8e0e8"));
    return p;
}

// Global QSS stylesheet. Named tokens are substituted with a replace chain at
// the bottom (QString::arg would corrupt the two-digit %10..%13 placeholders).
inline QString appStyleSheet() {
    QString qss = QStringLiteral(R"QSS(
QWidget {
    background-color: @panel@;
    color: @text@;
    font-family: "Segoe UI", "Microsoft YaHei", sans-serif;
    font-size: 10pt;
}
QLabel { background: transparent; }
QMainWindow, QDialog {
    background-color: @bg@;
}

/* ---- Window chrome ----------------------------------------------------- */
QWidget#titleBar, QWidget#dialogTitleBar {
    background-color: @bg@;
    border-bottom: 1px solid @border@;
}
QLabel#titleBarText {
    background: transparent;
    color: @text@;
    font-size: 10.5pt;
    font-weight: 600;
    padding-left: 2px;
}
QLabel#statusBadge {
    background-color: #e8f7f0;
    color: @accent@;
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
QToolButton#titleBarBtn:hover { background-color: @hover@; }
QToolButton#titleBarBtn:pressed { background-color: @borderStrong@; }
QToolButton#titleBarCloseBtn:hover { background-color: #e5534b; }

/* ---- Top toolbar / account -------------------------------------------- */
QWidget#topToolbar {
    background-color: @bg@;
    border-bottom: 1px solid @border@;
}
QToolButton#accountBtn {
    background: transparent;
    border: none;
    border-radius: 8px;
    color: @muted@;
    padding: 4px 10px;
    font-size: 9.5pt;
}
QToolButton#accountBtn:hover { background-color: @hover@; color: @text@; }
QToolButton#accountBtn::menu-indicator { image: none; }
QWidget#accountMenuHeader { background: transparent; }
QLabel#accountMenuName {
    background: transparent;
    color: @text@;
    font-size: 11pt;
    font-weight: 600;
}
QLabel#accountMenuBadge {
    background: transparent;
    color: @accent@;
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
    background-color: @hover@;
    border: 1px solid @border@;
}
QPushButton#iconBtn:pressed, QToolButton#iconBtn:pressed {
    background-color: @borderStrong@;
}
QPushButton#iconBtn:focus, QToolButton#iconBtn:focus {
    border: 1px solid @blue@;
}
QPushButton#iconBtn:disabled, QToolButton#iconBtn:disabled {
    background-color: transparent;
    border: 1px solid transparent;
}

/* The toolbar's leading icon group: small raised squares, concept-style. */
QToolButton#toolBtn {
    background-color: @bg@;
    border: 1px solid @border@;
    border-radius: 8px;
    min-width: 30px;
    max-width: 30px;
    min-height: 30px;
    max-height: 30px;
    padding: 0;
}
QToolButton#toolBtn:hover {
    background-color: @hover@;
    border: 1px solid #c5dcff;
}
QToolButton#toolBtn:pressed { background-color: @borderStrong@; }
QToolButton#toolBtn:focus { border: 1px solid @blue@; }

/* Blue outlined accent action (the concept's "连接站点" button). */
QPushButton#primaryBtn {
    background-color: #eff6ff;
    color: @blue@;
    font-weight: 600;
    border: 1px solid #a9c9fb;
    border-radius: 8px;
    padding: 6px;
    min-width: 34px;
}
QPushButton#primaryBtn:hover { background-color: #dceaff; border: 1px solid @blue@; }
QPushButton#primaryBtn:pressed { background-color: #c8ddfc; }
QPushButton#primaryBtn:disabled {
    background-color: @panel@;
    color: #aeb7c2;
    border: 1px solid @border@;
}

/* The concept's blue "连接站点" action in the top toolbar. */
QPushButton#connectSiteBtn {
    background-color: #eff6ff;
    color: @blue@;
    font-weight: 600;
    font-size: 9.5pt;
    border: 1px solid #a9c9fb;
    border-radius: 8px;
    padding: 6px 16px;
}
QPushButton#connectSiteBtn:hover {
    background-color: #dceaff;
    border: 1px solid @blue@;
}
QPushButton#connectSiteBtn:pressed { background-color: #c8ddfc; }

/* ---- Pane cards / breadcrumb bars -------------------------------------- */
QWidget#paneCard {
    background-color: @panel@;
    border: 1px solid @border@;
    border-radius: 12px;
}
QLabel#paneTitle {
    background-color: transparent;
    color: @text@;
    font-size: 9.5pt;
    font-weight: 600;
    padding: 2px 2px;
}
QWidget#paneHeader {
    background-color: @bg@;
    border: 1px solid @border@;
    border-radius: 10px;
}
QWidget#addressBar {
    background-color: @panel@;
    border: 1px solid @border@;
    border-radius: 10px;
}
QWidget#addressBar:focus-within { border: 1px solid #a9c9fb; }
QToolButton#crumbBtn {
    background: transparent;
    border: none;
    border-radius: 6px;
    color: @muted@;
    padding: 3px 6px;
    font-size: 9.5pt;
}
QToolButton#crumbBtn:hover { background-color: @hover@; color: @blue@; }
QToolButton#crumbBtn[accent="true"] { color: @accent@; font-weight: 600; }
QLabel#crumbSep {
    background: transparent;
    color: @muted@;
    font-size: 11pt;
    padding: 0 2px;
}
QFrame#vline {
    background-color: @borderStrong@;
    border: none;
    max-width: 1px;
    min-width: 1px;
}
/* The connect dialog's site list pane: one hairline frame, no inner rules. */
QFrame#sitePane {
    background-color: @bg@;
    border: 1px solid @border@;
    border-radius: 10px;
}
QFrame#sitePane QTreeWidget {
    border: none;
    border-radius: 0;
}

/* ---- Tables (inside cards: borderless, airy rows) ---------------------- */
QTableView, QTreeView, QListView, QListWidget {
    background-color: @bg@;
    alternate-background-color: @panel@;
    border: 1px solid @border@;
    border-radius: 10px;
    gridline-color: transparent;
    selection-background-color: @selection@;
    selection-color: @text@;
    outline: none;
}
QTableView::item, QTreeView::item, QListWidget::item {
    padding: 6px 10px;
    border: none;
}
QTableView::item:hover, QTreeView::item:hover, QListWidget::item:hover {
    background-color: @hover@;
}
QTableView::item:selected, QTreeView::item:selected, QListWidget::item:selected {
    background-color: @selection@;
    color: @text@;
    border-left: 3px solid @blue@;
}
QHeaderView::section {
    background-color: transparent;
    color: @muted@;
    border: none;
    /* Only the head/content hairline remains: no permanent column rules. */
    border-bottom: 1px solid @border@;
    padding: 9px 10px;
    font-size: 9.5pt;
    font-weight: 600;
}
/* The resize edge appears only on the column under the pointer, so the
   header stays clean while the draggable boundary is still unmistakable. */
QHeaderView::section:hover {
    background-color: @hover@;
    color: @text@;
    border-right: 2px solid @blue@;
}

/* ---- Inputs ------------------------------------------------------------ */
QLineEdit, QComboBox, QSpinBox, QTextEdit, QPlainTextEdit {
    background-color: @bg@;
    border: 1px solid @borderStrong@;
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
    border: 1px solid @blue@;
}
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled {
    color: #aeb7c2;
    background-color: @panel@;
}
QLineEdit[ftpflowInlineEdit="true"] {
    padding: 0 4px;
    border-radius: 4px;
}
QLineEdit#pathEdit {
    background: transparent;
    border: none;
    padding: 4px 6px;
    color: @text@;
}
QLineEdit#pathEdit:focus, QLineEdit#pathEdit:hover { border: none; }
QLineEdit[readOnly="true"] {
    background-color: transparent;
    color: @muted@;
    border: 1px solid transparent;
}
QComboBox::drop-down, QSpinBox::up-button, QSpinBox::down-button {
    border: none;
    width: 16px;
}
QComboBox QAbstractItemView {
    background-color: @bg@;
    border: 1px solid @borderStrong@;
    border-radius: 8px;
    selection-background-color: @selection@;
    selection-color: @text@;
    padding: 4px;
}

/* ---- Buttons ----------------------------------------------------------- */
QPushButton {
    background-color: @bg@;
    border: 1px solid @borderStrong@;
    border-radius: 8px;
    padding: 6px 14px;
    font-size: 9.5pt;
    color: @text@;
}
QPushButton:hover { background-color: @hover@; border: 1px solid #a9c9fb; }
QPushButton:pressed { background-color: #dceaff; }
QPushButton:focus { border: 1px solid @blue@; }
QPushButton:disabled {
    color: #aeb7c2;
    background-color: @panel@;
    border: 1px solid @border@;
}
QPushButton[accent="true"] {
    background-color: @accent@;
    color: #ffffff;
    font-weight: 600;
    border: none;
}
QPushButton[accent="true"]:hover { background-color: #009464; }
QPushButton[danger="true"] {
    background-color: @danger@;
    color: #ffffff;
    font-weight: 600;
    border: none;
}
QPushButton#emergencyStopBtn {
    color: @danger@;
    font-weight: 600;
    border: 1px solid #f3c4c1;
    background-color: #fff6f5;
}
QPushButton#emergencyStopBtn:hover {
    background-color: @danger@;
    color: #ffffff;
}

/* ---- Menus ------------------------------------------------------------- */
QMenuBar { background-color: @bg@; border-bottom: 1px solid @border@; }
QMenuBar::item:selected { background-color: @hover@; }
QMenu {
    background-color: @bg@;
    border: 1px solid @borderStrong@;
    border-radius: 10px;
    padding: 5px;
}
QMenu::item { padding: 6px 26px 6px 22px; border-radius: 5px; color: @text@; }
QMenu::item:selected { background-color: @selection@; color: @blue@; }
QMenu::item:disabled { color: #aeb7c2; }
QMenu::separator { height: 1px; background-color: @border@; margin: 5px 8px; }

/* ---- Tabs -------------------------------------------------------------- */
QTabWidget::pane {
    background-color: @bg@;
    border: none;
    top: -1px;
}
QTabBar { background: transparent; border: none; }
QTabBar::tab {
    background: transparent;
    color: @muted@;
    border: none;
    border-bottom: 2px solid transparent;
    border-radius: 0;
    padding: 7px 14px;
    margin-right: 2px;
    font-size: 9.5pt;
}
QTabBar::tab:hover:!selected { background-color: @hover@; color: @text@; }
QTabBar::tab:selected {
    background-color: transparent;
    color: @blue@;
    font-weight: 600;
    border-bottom: 2px solid @blue@;
}
QTabBar::tab:last {
    padding: 7px 9px;
    margin-left: 6px;
    background: transparent;
    color: @muted@;
    border-bottom: 2px solid transparent;
}
QTabBar::tab:last:hover { background-color: @hover@; color: @blue@; }
QToolButton#tabCloseBtn {
    background: transparent;
    border: none;
    border-radius: 4px;
    padding: 2px;
}
QToolButton#tabCloseBtn:hover { background-color: @hover@; }

/* ---- Dock / queue ------------------------------------------------------ */
QDockWidget { titlebar-close-icon: none; titlebar-normal-icon: none; }
QDockWidget::title {
    background-color: @bg@;
    padding: 6px;
    border-bottom: 1px solid @border@;
    font-weight: 600;
}
QWidget#dockTitleBar { background-color: @bg@; border-bottom: 1px solid @border@; }
QToolButton#dockCloseBtn {
    background: transparent;
    border: none;
    border-radius: 5px;
    margin: 2px;
}
QToolButton#dockCloseBtn:hover { background-color: @hover@; }
QWidget#dockBar { background-color: @bg@; border-top: 1px solid @border@; }
QLabel#dockHint {
    background: transparent;
    color: @muted@;
    font-size: 9pt;
    padding: 0 2px;
}
QPushButton#segBtn {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 4px 10px;
    font-size: 9pt;
    color: @muted@;
}
QPushButton#segBtn:hover { background-color: @hover@; color: @text@; }
QPushButton#segBtn:checked {
    background-color: @selection@;
    border: 1px solid #c5dcff;
    color: @blue@;
    font-weight: 600;
}

/* ---- Always-visible queue summary card (concept's bottom strip) -------- */
QWidget#queueSummary {
    background-color: @panel@;
    border: 1px solid @border@;
    border-radius: 12px;
}
QLabel#queueStat {
    background: transparent;
    color: @text@;
    font-size: 9.5pt;
    font-weight: 600;
}
QLabel#queueChip {
    background-color: @bg@;
    border: 1px solid @border@;
    border-radius: 6px;
    color: @text@;
    font-size: 9.5pt;
    font-weight: 600;
    padding: 4px 12px;
}
QLabel#queueRate {
    background: transparent;
    color: @muted@;
    font-size: 9pt;
}

/* ---- Empty state (remote pane before a session exists) ------------------ */
QLabel#emptyIcon { background: transparent; padding: 4px; }
QLabel#emptyTitle {
    background: transparent;
    color: @text@;
    font-size: 13pt;
    font-weight: 600;
}
QLabel#emptyHint {
    background: transparent;
    color: @muted@;
    font-size: 9.5pt;
}

/* ---- Status bar -------------------------------------------------------- */
QStatusBar {
    background-color: @bg@;
    border-top: 1px solid @border@;
    color: @muted@;
    font-size: 9pt;
}
QStatusBar QLabel { color: @muted@; background: transparent; }
QLabel#transferStatLabel { color: @accent@; font-weight: 600; }
QToolTip {
    background-color: @bg@;
    color: @text@;
    border: 1px solid @borderStrong@;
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
    background-color: @panel@;
    border: 1px solid @border@;
    border-radius: 6px;
    text-align: center;
    color: @text@;
    font-size: 9pt;
}
QProgressBar::chunk { background-color: @accent@; border-radius: 5px; }
QProgressBar#queueProgressBar { border: none; background-color: #e3ecf5; }
QProgressBar#queueProgressBar::chunk { background-color: @accent@; border-radius: 6px; }
QCheckBox, QRadioButton { color: @text@; spacing: 7px; }
QCheckBox::indicator, QRadioButton::indicator {
    width: 16px; height: 16px;
    background-color: @bg@;
    border: 1px solid @borderStrong@;
    border-radius: 4px;
}
QCheckBox::indicator:hover, QRadioButton::indicator:hover {
    border: 1px solid @blue@;
}
QCheckBox::indicator:checked, QRadioButton::indicator:checked {
    background-color: @accent@;
    border: 1px solid @accent@;
}
)QSS");
    qss.replace("@bg@", kBg)
        .replace("@text@", kText)
        .replace("@field@", kField)
        .replace("@panel@", kPanel)
        .replace("@border@", kBorder)
        .replace("@selection@", kSelection)
        .replace("@hover@", kHover)
        .replace("@muted@", kMuted)
        .replace("@accent@", kAccent)
        .replace("@danger@", kDanger)
        .replace("@surface@", kSurface)
        .replace("@borderStrong@", kBorderStrong)
        .replace("@blue@", kBlue);
    return qss;
}

// Apply the light theme to the running application.
inline void applyAppTheme(QApplication& app) {
    app.setPalette(appPalette());
    app.setStyleSheet(appStyleSheet());
}

}  // namespace ftpflow
