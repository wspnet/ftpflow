// ftpflow -- rounded card container for the light card-based UI.
//
// Qt's stylesheet engine does not paint `background-color` or
// `border-radius` on a plain QWidget container (not even with
// WA_StyledBackground under Fusion), and QPalette::Window with
// setAutoFillBackground(true) only draws square corners. The approved
// concept is built on real rounded cards, so this small widget owns exactly
// that: an antialiased, hairline-bordered rounded rectangle behind its
// children. No Q_OBJECT -> no moc dependency, safe to include anywhere.
#pragma once

#include <QtGui/QColor>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPen>
#include <QtWidgets/QWidget>

namespace ftpflow {

class RoundedCard : public QWidget {
public:
    explicit RoundedCard(QWidget* parent = nullptr, int radius = 12)
        : QWidget(parent), radius_(radius) {
        // The card paints itself; Qt's auto-fill would put square corners
        // behind (or over) the rounded path.
        setAutoFillBackground(false);
        setAttribute(Qt::WA_StyledBackground, false);
    }

    void setCardFill(const QColor& c) { fill_ = c; update(); }
    void setCardBorder(const QColor& c) { stroke_ = c; update(); }
    void setCardRadius(int r) { radius_ = r; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(stroke_, 1.0));
        p.setBrush(fill_);
        p.drawRoundedRect(r, radius_, radius_);
    }

private:
    QColor fill_{0xed, 0xf3, 0xfa};
    QColor stroke_{0xdd, 0xe5, 0xee};
    int radius_ = 12;
};

}  // namespace ftpflow
