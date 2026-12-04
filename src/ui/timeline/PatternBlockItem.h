#pragma once

// One pattern placement in the playlist: ONE block on ONE playlist lane
// (FL Studio style), whatever number of channel clips it is made of.
//
//  - body in the pattern's colour, its name in a title strip, and a preview
//    of every channel's notes (channels stacked as thin rows) from a cached
//    pixmap (renderPreview, one per pattern revision and size);
//  - click selects (Shift toggles), drag moves it along the grid and between
//    lanes with a ghost, Ctrl+drag duplicates; the change is reported on
//    release (Callbacks::dropped), never applied here (the playlist applies
//    the same offset to every selected block);
//  - double-click asks to open the pattern, right-click for a menu.
//
// The item never changes the project itself: every callback is expected to
// defer its work (the playlist rebuilds, deleting this item, as a result).

#include "PlaylistLanes.h"
#include <QGraphicsRectItem>
#include <QPixmap>
#include <functional>

namespace OpenDaw {

class GridSnapper;

class PatternBlockItem : public QGraphicsRectItem {
public:
    struct Callbacks {
        std::function<int(double sceneY)> laneAtY;     // lane under a scene y (clamped)
        std::function<double(int lane)> laneTop;       // scene y of a lane's top
        std::function<void(int placementId, double startBeat, int lane, bool duplicate)> dropped;
        std::function<void(int patternId)> openRequested;
        std::function<void(int placementId, QPoint screenPos)> menuRequested;
    };

    PatternBlockItem(const playlist::PatternBlock& block, double pixelsPerBeat, double laneHeight,
                     const QPixmap& preview, const GridSnapper* snapper, Callbacks callbacks);

    const playlist::PatternBlock& block() const { return block_; }
    int placementId() const { return block_.placementId; }
    int patternId() const { return block_.patternId; }

    // Height of the title strip for a block of this height.
    static double titleHeight(double blockHeight);
    // The note preview of a pattern for a block preview area of `size`
    // (device-independent pixels).
    static QPixmap renderPreview(const Pattern& p, QSize size, const QColor& colour, qreal dpr);

    enum { Type = QGraphicsItem::UserType + 40 };
    int type() const override { return Type; }

protected:
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

private:
    void updateGhost(QPointF scenePos);

    playlist::PatternBlock block_;
    double ppb_ = 40.0;
    double laneHeight_ = 40.0;
    QPixmap preview_;
    const GridSnapper* snapper_ = nullptr;
    Callbacks cb_;

    bool pressed_ = false;
    bool dragging_ = false;
    bool duplicate_ = false;
    QPointF pressScene_;
    double dragBeat_ = 0.0;
    int dragLane_ = 0;
    QGraphicsRectItem* ghost_ = nullptr;   // child item: deleted with the block
};

} // namespace OpenDaw
