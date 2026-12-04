#pragma once

// The header column of the playlist's pattern lanes ("Playlist 1",
// "Playlist 2", ...), FL Studio style: one row per lane with
//  - a colour strip (the lane's colour; click it to change it),
//  - a mute LED (green while the lane plays, dark when muted, dim while
//    another lane is soloed),
//  - the lane's name (double-click to rename in place: Enter commits, Esc
//    cancels, clicking away commits),
//  - a solo button,
// and a right-click menu (laneMenuRequested; TimelineView builds it). It sits
// first in the timeline's header column and is exactly as tall as the lanes
// section less the 1px gap every header leaves to the next one.
//
// The header never changes the project: it reports what was asked through
// its signals and the playlist applies it from the event loop (the rows are
// updated by the next setLanes()).

#include "engine/PatternManager.h"
#include <QPointer>
#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

namespace OpenDaw {

class PatternLaneRow : public QWidget {
    Q_OBJECT
public:
    PatternLaneRow(int lane, QWidget* parent);

    int lane() const { return lane_; }
    const PlaylistLaneInfo& info() const { return info_; }
    void setInfo(const PlaylistLaneInfo& info);   // also sets lane()

    QLabel* nameLabel() const { return nameLabel_; }
    QPushButton* muteButton() const { return muteBtn_; }
    QPushButton* soloButton() const { return soloBtn_; }
    QLineEdit* renameEditor() const { return editor_.data(); }
    void startRename();

signals:
    void muteToggled(int lane, bool muted);
    void soloToggled(int lane, bool solo);
    void renameRequested(int lane, const QString& name);
    void colourRequested(int lane);
    void menuRequested(int lane, QPoint globalPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    bool eventFilter(QObject* obj, QEvent* event) override;

private:
    void layoutChildren();
    void updateButtons();
    void finishRename(bool commit);
    QRect stripRect() const;

    int lane_ = 0;
    PlaylistLaneInfo info_;
    QLabel* nameLabel_ = nullptr;
    QPushButton* muteBtn_ = nullptr;
    QPushButton* soloBtn_ = nullptr;
    QPointer<QLineEdit> editor_;
    bool finishing_ = false;
};

class PatternLaneHeader : public QWidget {
    Q_OBJECT
public:
    explicit PatternLaneHeader(QWidget* parent = nullptr);

    // Lane count and height in the scene; resizes the widget to match.
    // `lanes` holds each lane's settings (missing ones: defaults).
    void setLanes(int count, double laneHeight, const QVector<PlaylistLaneInfo>& lanes = {});
    int laneCount() const { return count_; }
    double laneHeight() const { return laneHeight_; }
    PatternLaneRow* row(int lane) const;
    // Opens the in-place name editor of a lane ("Rename..." in the menu).
    void startRename(int lane);

signals:
    // Right-click on a lane (lane index, global position).
    void laneMenuRequested(int lane, QPoint globalPos);
    void muteToggled(int lane, bool muted);
    void soloToggled(int lane, bool solo);
    void renameRequested(int lane, const QString& name);
    void colourRequested(int lane);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    int count_ = 0;
    double laneHeight_ = 40.0;
    QVector<PatternLaneRow*> rows_;
};

} // namespace OpenDaw
