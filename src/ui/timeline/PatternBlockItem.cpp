#include "PatternBlockItem.h"
#include "GridSnapper.h"
#include "utils/ThemeManager.h"

#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionGraphicsItem>
#include <algorithm>
#include <cmath>

namespace OpenDaw {

namespace {
constexpr double kDragThresholdPx = 4.0;
constexpr double kCornerRadius = 3.0;
}

PatternBlockItem::PatternBlockItem(const playlist::PatternBlock& block, double pixelsPerBeat,
                                   double laneHeight, const QPixmap& preview,
                                   const GridSnapper* snapper, Callbacks callbacks)
    : block_(block), ppb_(pixelsPerBeat), laneHeight_(laneHeight), preview_(preview),
      snapper_(snapper), cb_(std::move(callbacks))
{
    setFlags(ItemIsSelectable);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setCursor(QCursor(Qt::OpenHandCursor));
    setRect(0, 0, std::max(2.0, block_.lengthBeats * ppb_), std::max(4.0, laneHeight_ - 2.0));
    setPen(Qt::NoPen);
    setToolTip(QStringLiteral("%1\nDrag to move, Ctrl+drag to duplicate, double-click to open in the "
                              "Channel Rack, right-click for more").arg(block_.name));
}

double PatternBlockItem::titleHeight(double blockHeight)
{
    return std::clamp(std::round(blockHeight * 0.3), 9.0, 15.0);
}

QPixmap PatternBlockItem::renderPreview(const Pattern& p, QSize size, const QColor& colour, qreal dpr)
{
    if (size.width() < 2 || size.height() < 2) return {};
    dpr = std::max<qreal>(1.0, dpr);
    QPixmap pix(QSize(int(std::ceil(size.width() * dpr)), int(std::ceil(size.height() * dpr))));
    pix.setDevicePixelRatio(dpr);
    pix.fill(Qt::transparent);
    if (p.channels.isEmpty() || p.lengthSteps <= 0) return pix;

    QPainter g(&pix);
    g.setRenderHint(QPainter::Antialiasing, false);
    const double w = size.width();
    const double h = size.height();
    const int rows = int(p.channels.size());
    const double rowH = h / double(rows);
    const double stepW = w / double(p.lengthSteps);
    QColor note = colour.lighter(150);
    note.setAlpha(235);
    QColor rowLine = colour.darker(200);
    rowLine.setAlpha(90);

    for (int r = 0; r < rows; ++r) {
        const auto& ch = p.channels[r];
        const double y0 = r * rowH;
        if (rows > 1 && rowH >= 4.0) {
            g.setPen(QPen(rowLine, 1.0));
            g.drawLine(QPointF(0, y0 + rowH - 0.5), QPointF(w, y0 + rowH - 0.5));
        }
        // Pitched channels: notes spread over the row by pitch.
        int lo = 127, hi = 0;
        for (const auto& n : ch.notes) {
            const int pitch = n.note < 0 ? 60 : n.note;
            lo = std::min(lo, pitch);
            hi = std::max(hi, pitch);
        }
        const double inner = std::max(1.0, rowH * 0.72);
        const double pad = (rowH - inner) / 2.0;
        const int span = hi - lo;
        const double barH = span > 0 ? std::max(1.0, std::min(inner, inner / double(span + 1) * 2.0))
                                     : inner;
        for (const auto& n : ch.notes) {
            const int pitch = n.note < 0 ? 60 : n.note;
            const double x = n.startStep * stepW;
            const double nw = std::max(1.5, std::min(n.lengthSteps, double(p.lengthSteps) - n.startStep) * stepW - 0.5);
            double y = y0 + pad;
            if (span > 0) y += (inner - barH) * (1.0 - double(pitch - lo) / double(span));
            g.fillRect(QRectF(x, y, nw, barH), note);
        }
    }
    return pix;
}

void PatternBlockItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    auto& theme = ThemeManager::instance().current();
    const QRectF r = rect();
    const QColor base = block_.colour.isValid() ? block_.colour : theme.accent;
    const bool sel = isSelected();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    // A muted lane's blocks (or every lane but the soloed ones) are dimmed.
    if (block_.muted) painter->setOpacity(painter->opacity() * 0.38);
    QPainterPath body;
    body.addRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), kCornerRadius, kCornerRadius);

    QColor fill = base.darker(sel ? 190 : 240);
    fill.setAlpha(235);
    painter->fillPath(body, fill);

    // Title strip in the pattern's colour.
    const double th = std::min(titleHeight(r.height()), r.height());
    painter->save();
    painter->setClipPath(body);
    painter->fillRect(QRectF(r.left(), r.top(), r.width(), th), sel ? base.lighter(115) : base);
    painter->restore();

    // Note preview below the title. A very long block's preview is rendered
    // narrower (pixmap size limits) and stretched over the block.
    if (!preview_.isNull()) {
        painter->save();
        painter->setClipPath(body);
        const QSizeF natural = preview_.deviceIndependentSize();
        double w = natural.width();
        if (w + 1.5 < r.width() - 2.0) w = r.width() - 2.0;
        painter->drawPixmap(QRectF(r.left() + 1.0, r.top() + th + 1.0, w, natural.height()), preview_,
                            QRectF(preview_.rect()));
        painter->restore();
    }

    // Name.
    if (r.width() > 14.0) {
        QFont f = painter->font();
        f.setPixelSize(int(std::clamp(th - 3.0, 7.0, 11.0)));
        f.setBold(true);
        painter->setFont(f);
        painter->setPen(ThemeManager::readableTextOn(sel ? base.lighter(115) : base));
        const QRectF textRect(r.left() + 4.0, r.top(), r.width() - 6.0, th);
        painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(block_.name, Qt::ElideRight, int(textRect.width())));
    }

    painter->setBrush(Qt::NoBrush);
    painter->setPen(sel ? QPen(theme.text, 2.0) : QPen(base.darker(150), 1.0));
    painter->drawPath(body);
    painter->restore();
}

void PatternBlockItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        // Right button: keep the selection for the context menu.
        if (!isSelected()) {
            if (scene()) scene()->clearSelection();
            setSelected(true);
        }
        event->accept();
        return;
    }
    if (event->modifiers() & Qt::ShiftModifier) {
        setSelected(!isSelected());
    } else if (!isSelected()) {
        if (scene()) scene()->clearSelection();
        setSelected(true);
    }
    pressed_ = true;
    dragging_ = false;
    duplicate_ = (event->modifiers() & Qt::ControlModifier) != 0;
    pressScene_ = event->scenePos();
    dragBeat_ = block_.startBeat;
    dragLane_ = block_.lane;
    event->accept();
}

void PatternBlockItem::updateGhost(QPointF scenePos)
{
    double beat = block_.startBeat + (scenePos.x() - pressScene_.x()) / ppb_;
    if (snapper_) beat = snapper_->snapBeat(beat);
    dragBeat_ = std::max(0.0, beat);
    dragLane_ = cb_.laneAtY ? std::max(0, cb_.laneAtY(scenePos.y())) : block_.lane;

    if (!ghost_) {
        auto& theme = ThemeManager::instance().current();
        ghost_ = new QGraphicsRectItem(rect(), this);
        QColor c = block_.colour.isValid() ? block_.colour : theme.accent;
        c.setAlpha(110);
        ghost_->setBrush(c);
        ghost_->setPen(QPen(theme.text, 1.0, Qt::DashLine));
        ghost_->setAcceptedMouseButtons(Qt::NoButton);
        setZValue(zValue() + 50.0);   // above the other blocks while dragging
    }
    const double laneTop = cb_.laneTop ? cb_.laneTop(dragLane_) : pos().y() - 1.0;
    ghost_->setPos(dragBeat_ * ppb_ - pos().x(), laneTop + 1.0 - pos().y());
}

void PatternBlockItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
    if (!pressed_ || !(event->buttons() & Qt::LeftButton)) {
        event->ignore();
        return;
    }
    if (!dragging_) {
        if (QLineF(pressScene_, event->scenePos()).length() < kDragThresholdPx) return;
        dragging_ = true;
    }
    duplicate_ = duplicate_ || (event->modifiers() & Qt::ControlModifier);
    setCursor(QCursor(duplicate_ ? Qt::DragCopyCursor : Qt::ClosedHandCursor));
    updateGhost(event->scenePos());
    event->accept();
}

void PatternBlockItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !pressed_) {
        event->accept();
        return;
    }
    pressed_ = false;
    const bool wasDragging = dragging_;
    dragging_ = false;
    if (ghost_) {
        delete ghost_;
        ghost_ = nullptr;
        setZValue(zValue() - 50.0);
    }
    setCursor(QCursor(Qt::OpenHandCursor));
    event->accept();
    if (!wasDragging) return;
    const bool moved = std::abs(dragBeat_ - block_.startBeat) > 1.0e-6 || dragLane_ != block_.lane;
    if (!moved && !duplicate_) return;
    // A copy: the callback may (later) rebuild the playlist and delete this item.
    auto dropped = cb_.dropped;
    if (dropped) dropped(block_.placementId, dragBeat_, dragLane_, duplicate_);
}

void PatternBlockItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) return;
    event->accept();
    auto open = cb_.openRequested;
    if (open) open(block_.patternId);
}

void PatternBlockItem::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
    if (!isSelected()) {
        if (scene()) scene()->clearSelection();
        setSelected(true);
    }
    event->accept();
    auto menu = cb_.menuRequested;
    if (menu) menu(block_.placementId, event->screenPos());
}

} // namespace OpenDaw
