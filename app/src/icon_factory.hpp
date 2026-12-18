// ftpflow -- lightweight linear icon factory.
//
// Everything is drawn with QPainter at runtime (no QtSvg dependency, no .qrc
// to keep in sync, no external asset files). Glyphs share one 32x32 grid, one
// 2px round-capped stroke and the caller's palette color, so they stay crisp
// on any DPI and automatically match the active theme. A dimmed Disabled
// pixmap is registered explicitly so icon-only buttons read as inactive
// instead of showing a greyed-out raster blur.
#pragma once

#include <QtGui/QColor>
#include <QtGui/QIcon>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QPen>

namespace ftpflow {

enum class UiIcon {
    Up, Refresh, Connect, Disconnect, Terminal, Command, Browse, Queue,
    Account, ChevronRight, Plus, Settings, Stop, Upload, Download, Search,
    History, List, Layout,
};

inline QIcon uiIcon(UiIcon kind, const QColor& color) {
    constexpr int S = 32;
    auto draw = [kind](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        switch (kind) {
            case UiIcon::Up:
                p.drawLine(16, 24, 16, 9);
                p.drawPolyline(QPolygonF{{10, 15}, {16, 9}, {22, 15}});
                p.drawLine(8, 26, 24, 26);
                break;
            case UiIcon::Refresh:
                p.drawArc(QRectF(8, 8, 16, 16), 40 * 16, 275 * 16);
                p.drawPolyline(QPolygonF{{21, 7}, {25, 10}, {22, 14}});
                break;
            case UiIcon::Connect:
                p.drawRect(QRectF(19, 9, 6, 14));
                p.drawLine(7, 16, 17, 16);
                p.drawPolyline(QPolygonF{{13, 12}, {17, 16}, {13, 20}});
                break;
            case UiIcon::Disconnect:
                p.drawRect(QRectF(7, 9, 6, 14));
                p.drawLine(15, 16, 25, 16);
                p.drawPolyline(QPolygonF{{21, 12}, {25, 16}, {21, 20}});
                break;
            case UiIcon::Terminal:
                p.drawRoundedRect(QRectF(7, 8, 18, 16), 3, 3);
                p.drawPolyline(QPolygonF{{11, 14}, {14, 16}, {11, 18}});
                p.drawLine(16, 19, 21, 19);
                break;
            case UiIcon::Command:
                p.drawPolyline(QPolygonF{{18, 7}, {11, 18}, {16, 18},
                                         {14, 25}, {22, 14}, {17, 14},
                                         {18, 7}});
                break;
            case UiIcon::Browse:
                p.drawPolyline(QPolygonF{{7, 11}, {13, 11}, {15, 9},
                                         {24, 9}, {25, 10}, {25, 23},
                                         {24, 24}, {8, 24}, {7, 23},
                                         {7, 11}});
                p.drawLine(7, 14, 25, 14);
                break;
            case UiIcon::Queue:
                p.drawLine(8, 10, 24, 10);
                p.drawLine(8, 16, 20, 16);
                p.drawLine(8, 22, 17, 22);
                break;
            case UiIcon::Account:
                p.drawEllipse(QPointF(16, 12), 4, 4);
                p.drawArc(QRectF(8, 17, 16, 13), 0, 180 * 16);
                break;
            case UiIcon::ChevronRight:
                p.drawPolyline(QPolygonF{{13, 10}, {19, 16}, {13, 22}});
                break;
            case UiIcon::Plus:
                p.drawLine(16, 9, 16, 23);
                p.drawLine(9, 16, 23, 16);
                break;
            case UiIcon::Settings:
                p.drawLine(7, 12, 25, 12);
                p.drawLine(7, 20, 25, 20);
                p.drawEllipse(QPointF(13, 12), 3, 3);
                p.drawEllipse(QPointF(20, 20), 3, 3);
                break;
            case UiIcon::Stop:
                p.drawRoundedRect(QRectF(10, 10, 12, 12), 2, 2);
                break;
            case UiIcon::Upload:
                p.drawLine(16, 22, 16, 8);
                p.drawPolyline(QPolygonF{{11, 13}, {16, 8}, {21, 13}});
                p.drawLine(8, 25, 24, 25);
                break;
            case UiIcon::Download:
                p.drawLine(16, 8, 16, 22);
                p.drawPolyline(QPolygonF{{11, 17}, {16, 22}, {21, 17}});
                p.drawLine(8, 25, 24, 25);
                break;
            case UiIcon::Search:
                p.drawEllipse(QPointF(14, 14), 6, 6);
                p.drawLine(19, 19, 25, 25);
                break;
            case UiIcon::History:   // clock with hands
                p.drawEllipse(QPointF(16, 16), 8, 8);
                p.drawPolyline(QPolygonF{{16, 10}, {16, 16}, {20, 19}});
                break;
            case UiIcon::List:      // bulleted list
                p.drawRoundedRect(QRectF(7, 9, 4, 4), 1, 1);
                p.drawRoundedRect(QRectF(7, 14, 4, 4), 1, 1);
                p.drawRoundedRect(QRectF(7, 19, 4, 4), 1, 1);
                p.drawLine(14, 11, 25, 11);
                p.drawLine(14, 16, 25, 16);
                p.drawLine(14, 21, 25, 21);
                break;
            case UiIcon::Layout:    // sidebar + two stacked panels
                p.drawRoundedRect(QRectF(7, 8, 8, 16), 2, 2);
                p.drawRoundedRect(QRectF(18, 8, 7, 7), 2, 2);
                p.drawRoundedRect(QRectF(18, 18, 7, 7), 2, 2);
                break;
        }
    };

    QPixmap normal(S, S);
    normal.fill(Qt::transparent);
    QPainter p(&normal);
    p.setRenderHint(QPainter::Antialiasing, true);
    draw(p, color);
    p.end();

    QColor dim = color;
    dim.setAlpha(80);
    QPixmap off(S, S);
    off.fill(Qt::transparent);
    QPainter q(&off);
    q.setRenderHint(QPainter::Antialiasing, true);
    draw(q, dim);
    q.end();

    QIcon icon;
    icon.addPixmap(normal, QIcon::Normal, QIcon::Off);
    icon.addPixmap(normal, QIcon::Active, QIcon::Off);
    icon.addPixmap(off, QIcon::Disabled, QIcon::Off);
    return icon;
}

}  // namespace ftpflow
