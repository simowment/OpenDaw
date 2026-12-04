#pragma once

#include <functional>

#include "TimeRuler.h"
#include "GridSnapper.h"
#include "ClipItem.h"
#include "TrackHeaderWidget.h"
#include "FolderHeaderWidget.h"
#include "AutomationLaneItem.h"
#include "AutomationLaneHeader.h"
#include "TakeLanes.h"
#include "RecordingPreview.h"
#include "EditTool.h"
#include "MarkerTempoLane.h"
#include "VideoTrackLane.h"
#include "PatternBlockItem.h"
#include "PatternLaneHeader.h"
#include "PlaylistLanes.h"
#include "engine/EditManager.h"
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QScrollBar>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QEvent>
#include <QLabel>
#include <vector>
#include <memory>
#include <unordered_map>

namespace OpenDaw {

class PatternManager;

class TimelineScene : public QGraphicsScene {
    Q_OBJECT

public:
    explicit TimelineScene(QObject* parent = nullptr);
    void cancelBackgroundDrag();

protected:
    void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
    void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
    void dropEvent(QGraphicsSceneDragDropEvent* event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

signals:
    void fileDropped(const QString& filePath, double beat, int trackIndex);
    void emptyAreaDoubleClicked(double sceneX, double sceneY);
    void backgroundClicked(double sceneX, double sceneY);
    void backgroundRightClicked(QPointF scenePos, QPoint screenPos);
    void backgroundDragStarted(QPointF startScenePos);
    void backgroundDragUpdated(QPointF startScenePos, QPointF currentScenePos);
    void backgroundDragFinished(QPointF startScenePos, QPointF endScenePos);
    // Range, Razor and Eraser act on whatever is under the mouse, clips included.
    void toolDragStarted(QPointF startScenePos);
    void toolDragUpdated(QPointF startScenePos, QPointF currentScenePos);
    void toolDragFinished(QPointF startScenePos, QPointF endScenePos);
    void toolClicked(QPointF scenePos, Qt::KeyboardModifiers mods);

private:
    // True when the active tool handles this press instead of the items.
    bool toolTakesPress(QGraphicsSceneMouseEvent* event) const;
    bool toolPressed_ = false;
    bool toolDragging_ = false;
    QPointF toolStartScenePos_;
    bool backgroundDragCandidate_ = false;
    bool backgroundDragging_ = false;
    QPointF backgroundDragStartScenePos_;
};

struct TrackLayoutInfo {
    int trackIndex = 0;
    te::EditItemID trackId;   // the row's track: view state follows it across rebuilds
    double yOffset = 0.0;
    double clipRowHeight = 96.0;
    bool automationVisible = false;
    bool collapsed = false;
    double automationLaneHeight = 80.0;
    te::AutomatableParameter* shownParam = nullptr;
    bool takesVisible = false;
    int takeLaneCount = 0;
    // Take lanes sit between the clip row and the automation lane.
    double takesHeight() const {
        return (takesVisible && !collapsed) ? takeLaneCount * TakeLaneItem::kLaneHeight : 0.0;
    }
    double automationLaneY() const { return yOffset + clipRowHeight + takesHeight(); }
    double totalHeight() const {
        return clipRowHeight + takesHeight()
             + ((automationVisible && !collapsed) ? automationLaneHeight : 0.0);
    }
};

class TimelineView : public QWidget {
    Q_OBJECT

public:
    explicit TimelineView(EditManager* editMgr, QWidget* parent = nullptr);

    void setPixelsPerBeat(double ppb);
    double pixelsPerBeat() const { return pixelsPerBeat_; }

    void setTrackHeight(double h);
    double trackHeight() const { return trackHeight_; }

    GridSnapper& snapper() { return snapper_; }
    const GridSnapper& snapper() const { return snapper_; }

    void zoomIn();
    void zoomOut();
    void zoomVerticalIn();
    void zoomVerticalOut();

    te::AudioTrack* selectedTrack() const { return selectedTrack_; }
    void rebuildClips();

    // ── Pattern lanes (FL-style playlist tracks) ────────────────────────────
    // With a pattern manager the playlist opens with a section of lanes
    // ("Playlist 1", ...) where every pattern placement is drawn as ONE
    // block, and the channel tracks that only hold pattern clips are hidden
    // (see PlaylistLanes.h). The manager outlives the view.
    void setPatternManager(PatternManager* patterns);
    // Shows the hidden channel tracks again (for their automation lanes,
    // takes...). Saved in QSettings playlist/showChannelTracks.
    void setShowChannelTracks(bool show);
    bool showChannelTracks() const { return showChannelTracks_; }
    // Ids of the selected pattern blocks.
    QVector<int> selectedPlacements() const;
    int patternLaneCount() const { return patternLaneCount_; }
    PatternLaneHeader* patternLaneHeader() const { return patternLaneHeader_; }

signals:
    // Double-click on a pattern block (or its "Open in Channel Rack"): the
    // pattern was made the current one; the window shows the Channel Rack.
    void patternOpenRequested(int patternId);
    void showChannelTracksChanged(bool show);
    void statusMessage(const QString& text, int timeoutMs);
    void snapModeChanged(SnapMode mode);
    void instrumentSelectRequested(te::AudioTrack* track);
    void splitHandsRequested(te::AudioTrack* track);
    void trackSelected(te::AudioTrack* track);
    void selectedClipsDeleted();
    void editToolChanged(EditTool tool);

public slots:
    void onTracksChanged();
    void onEditChanged();
    void onTransportPositionChanged();
    void onLoopToggled(bool enabled);
    void splitSelectedClipsAtPlayhead();
    void deleteSelectedClips();
    void copySelectedClips();
    void cutSelectedClips();
    void pasteClips();
    void setSelectedTrack(te::AudioTrack* track);
    void clearTrackSelection();
    void toggleMarkerTempoLane();
    void toggleVideoLane();
    bool isMarkerTempoLaneVisible() const;
    bool isVideoLaneVisible() const;
    void selectAllClips();
    void selectClipsAfterPlayhead();
    // Deletes the time selection if there is one, else the selected clips.
    void deleteSelection(bool ripple);
    void setEditTool(EditTool tool);
    // Moves the selected clips (or the time selection) one grid step.
    void nudgeSelection(int direction, bool fine);
    bool hasTimeSelection() const { return selection_.active; }
    // Empty when nothing is selected.
    tracktion::TimeRange timeSelectionRange() const
    {
        return selection_.active ? selectionTimeRange() : tracktion::TimeRange();
    }
    void loopTimeSelection();
    VideoTrackLane* videoLane() const { return videoLane_; }

private:
    bool eventFilter(QObject* watched, QEvent* event) override;
    // Header sync + scene rebuild when the header heights required it.
    void rebuildTrackHeaders();
    // Brings the header column in line with the display items: keeps the
    // headers of tracks/folders still shown, retires the rest first (before
    // anything reads their tracks), creates headers only for new ones and
    // reorders. Returns true when the scene must be rebuilt (row heights
    // changed); the caller does that, so one change rebuilds it once.
    bool syncTrackHeaders();
    TrackHeaderWidget* createTrackHeader(te::AudioTrack* track, const TrackRoutingChoices& routing);
    FolderHeaderWidget* createFolderHeader(int folderId);
    void retireTrackHeader(TrackHeaderWidget* header);
    void retireFolderHeader(FolderHeaderWidget* header);
    // True when the track headers still show exactly the visible tracks.
    bool trackHeadersMatchVisibleTracks() const;
    void updateTempoDisplay();
    void drawGridLines();
    void updatePlayhead();
    void updateRecordingPreviews();
    void syncHeaderScroll();
    void handleFileDrop(const QString& path, double beat, int trackIndex);
    void handleEmptyAreaDoubleClick(double sceneX, double sceneY);
    void handleBackgroundDragStarted(QPointF startScenePos);
    void handleBackgroundDragUpdated(QPointF startScenePos, QPointF currentScenePos);
    void handleBackgroundDragFinished(QPointF startScenePos, QPointF endScenePos);
    void clearMidiClipDrawPreview();
    void selectClipItem(te::Clip* clip);
    void selectTrack(te::AudioTrack* track);

    // ── Pattern lanes ───────────────────────────────────────────────────────
    // Display items the playlist shows: hidden channel tracks left out.
    QVector<EditManager::DisplayItem> shownDisplayItems() const;
    double patternLaneHeight() const;
    double patternSectionHeight() const { return patternLaneCount_ * patternLaneHeight(); }
    bool inPatternSection(double sceneY) const { return patternLaneCount_ > 0 && sceneY >= 0.0 && sceneY < patternSectionHeight(); }
    int patternLaneAtSceneY(double sceneY) const;   // clamped to the lanes shown
    PatternBlockItem* blockItemAt(QPointF scenePos) const;
    void buildPatternBlocks(double sceneWidth, const std::vector<int>& selected);
    QPixmap patternPreview(const Pattern& p, QSize size);
    // Coalesced refresh after pattern signals: rebuilds only when what the
    // lanes show (or which tracks are hidden) changed.
    void schedulePatternRefresh();
    QString patternViewKey() const;
    void placeCurrentPatternAt(double sceneX, int lane);
    void showPlacementMenu(int placementId, QPoint screenPos);
    void showLaneMenu(int lane, double sceneX, QPoint screenPos);
    // Runs a lane-settings change from the event loop (never inside the
    // header's or a block's own event, which the refresh may delete).
    void deferLaneEdit(std::function<void(PatternManager&)> edit, bool restartPlayback = false);
    void chooseLaneColour(int lane);
    void choosePatternColour(int patternId);
    void openPattern(int patternId);
    // One undo step (a new one unless newTransaction is false: then they join
    // the current one); false when none was removed.
    bool removePlacements(const QVector<int>& placementIds, bool newTransaction = true);

    QPointer<PatternManager> patternMgr_;
    bool showChannelTracks_ = false;
    PatternLaneHeader* patternLaneHeader_ = nullptr;
    std::vector<PatternBlockItem*> patternBlockItems_;
    QVector<playlist::PatternBlock> patternBlocks_;   // as of the last rebuildLayout
    QVector<PlaylistLaneInfo> patternLaneInfos_;      // settings of the lanes shown
    int patternLaneCount_ = 0;                        // 0 = no lanes section
    bool patternRefreshScheduled_ = false;
    QString shownPatternKey_;
    std::vector<int> pendingSelectedPlacements_;
    struct PreviewCacheEntry { QString key; QPixmap pixmap; };
    std::unordered_map<int, PreviewCacheEntry> previewCache_;
    // Row state of tracks that are hidden for now (restored when shown again).
    std::map<uint64_t, TrackLayoutInfo> stashedRows_;

    EditManager* editMgr_;

    QHBoxLayout* topRowLayout_;
    QWidget*     headerCorner_;
    TimeRuler*   ruler_;

    MarkerTempoLane* markerTempoLane_ = nullptr;
    QWidget* markerTempoRow_ = nullptr;

    VideoTrackLane* videoLane_ = nullptr;
    QWidget* videoRow_ = nullptr;

    QHBoxLayout* bodyLayout_;
    QScrollArea* headerScrollArea_;
    QWidget*     headerContainer_;
    QVBoxLayout* headerVLayout_;
    QGraphicsView*  graphicsView_;
    TimelineScene*  scene_;

    double pixelsPerBeat_ = 40.0;
    double trackHeight_   = 96.0;
    GridSnapper snapper_;

    QGraphicsLineItem* playheadLine_ = nullptr;
    QGraphicsRectItem* loopOverlayItem_ = nullptr;
    QTimer playheadTimer_;

    std::vector<ClipItem*> clipItems_;
    std::vector<QGraphicsRectItem*> trackBgItems_;
    std::vector<QGraphicsLineItem*> gridLineItems_;
    std::vector<QGraphicsLineItem*> trackSeparatorItems_;
    std::vector<TrackHeaderWidget*> trackHeaders_;
    std::vector<FolderHeaderWidget*> folderHeaders_;
    QGraphicsRectItem* midiClipDrawPreviewItem_ = nullptr;
    te::AudioTrack* midiClipDrawTrack_ = nullptr;
    double midiClipDrawStartBeat_ = 0.0;
    bool isMidiClipDrawActive_ = false;
    te::AudioTrack* selectedTrack_ = nullptr;

    // Clipboard for copy/paste
    struct ClipboardEntry {
        juce::ValueTree state;
        int trackOffset = 0;
    };
    std::vector<ClipboardEntry> clipboardEntries_;
    int clipboardSourceTrackIndex_ = 0;

    // Time selection across tracks: the Range tool, or a drag on empty space.
    struct TimeSelection {
        bool active = false;
        double startBeat = 0.0;
        double endBeat = 0.0;
        std::vector<te::EditItemID> tracks;   // top to bottom
    };
    TimeSelection selection_;
    QGraphicsRectItem* selectionItem_ = nullptr;
    bool rangeFromBackground_ = false;   // a Smart-tool drag on empty space
    double selectionAnchorBeat_ = 0.0;
    int selectionAnchorTrack_ = 0;
    // A copied range: whole clips, trimmed to the range when pasted.
    struct RangeClipboard {
        bool valid = false;
        double startSecs = 0.0;
        double lengthSecs = 0.0;
        std::vector<std::pair<int, juce::ValueTree>> clips;   // (track offset, clip state)
        int firstTrack = 0;   // display index the range started on
    };
    RangeClipboard rangeClipboard_;

    void beginTimeSelection(QPointF scenePos);
    void updateTimeSelection(QPointF scenePos);
    void clearTimeSelection();
    void updateSelectionOverlay();
    juce::Array<te::AudioTrack*> selectionTracks() const;
    tracktion::TimeRange selectionTimeRange() const;
    void deleteTimeSelection(bool ripple);
    void handleToolClick(QPointF scenePos, Qt::KeyboardModifiers mods);
    ClipItem* clipItemAt(QPointF scenePos) const;
    std::vector<te::Clip*> withLinkedClips(const std::vector<te::Clip*>& clips) const;

    // Automation lane state
    std::vector<TrackLayoutInfo> layout_;
    std::vector<AutomationLaneItem*> automationLaneItems_;
    std::vector<AutomationLaneHeader*> automationLaneHeaders_;
    std::vector<QGraphicsRectItem*> laneResizeHandles_;
    std::vector<TakeLaneItem*> takeLaneItems_;
    std::vector<TakeLanesHeader*> takeLaneHeaders_;

    void rebuildLayout();
    void updateLoopOverlay();
    void setLoopInAtPlayhead();
    void setLoopOutAtPlayhead();
    void applyLoopRegionToTransport(double inBeat, double outBeat);
    void syncLoopStateFromTransport();
    void toggleAutomation(te::AudioTrack* track, bool visible);
    void toggleCollapse(te::AudioTrack* track, bool collapsed);
    void onAutomationParamChanged(int trackIndex, te::AutomatableParameter* param);
    int trackIndexAtSceneY(double sceneY) const;
    double trackYOffset(int trackIndex) const;
    void cleanupAutomationItems();
    void rebuildAutomationLanes(double sceneWidth);
    void toggleTakes(te::AudioTrack* track, bool visible);
    void cleanupTakeLaneItems();
    void rebuildTakeLanes(double sceneWidth);

    // Track transport state for automation refresh
    bool wasPlaying_ = false;
    std::map<te::EditItemID, RecordingPreviewItem*> recordingPreviews_;
    std::map<te::EditItemID, LooperPrintPreviewItem*> looperPreviews_;

    // Folder divider positions in the scene
    struct FolderDividerInfo {
        int folderId = 0;
        double yOffset = 0.0;
        static constexpr double kHeight = 28.0;
    };
    std::vector<FolderDividerInfo> folderDividers_;

    // Ordered list of all headers (folders + tracks) for drag reorder
    struct OrderedHeader {
        bool isFolder = false;
        int folderId = 0;
        te::AudioTrack* track = nullptr;
        QWidget* widget = nullptr;
    };
    std::vector<OrderedHeader> orderedHeaders_;

    juce::Array<te::AudioTrack*> getVisibleTracks() const;

    bool insideTracksChanged_ = false;
    bool editChangedWhileInTracksChanged_ = false;
    // Edit change count the clips and headers last showed: an editChanged
    // with an equal count (the one following tracksChanged for the same
    // operation) has nothing to rebuild.
    EditStateStamp editStamp_;
    uint64_t shownStamp_ = 0;

    // Live track/folder reorder state
    int reorderDragSourceIndex_ = -1;
    int reorderCurrentIndex_ = -1;
    int reorderGroupSize_ = 1;
    QLabel* reorderGhost_ = nullptr;
    int reorderLastGlobalY_ = 0;
    bool reorderDroppedOnFolder_ = false;
    int reorderDropFolderId_ = 0;

    void onTrackDragStarted(TrackHeaderWidget* header);
    void onTrackDragMoved(TrackHeaderWidget* header, int globalY);
    void onTrackDragFinished(TrackHeaderWidget* header);
    void onFolderDragStarted(FolderHeaderWidget* header);
    void onFolderDragMoved(FolderHeaderWidget* header, int globalY);
    void onFolderDragFinished(FolderHeaderWidget* header);
    void commitReorder();

    // Lane resize
    bool laneResizing_ = false;
    int laneResizeTrackIndex_ = -1;
    double laneResizeStartHeight_ = 0.0;
    double laneResizeStartY_ = 0.0;

    static constexpr int HEADER_WIDTH = metrics::kTrackHeaderWidth;
    static constexpr double kCollapsedTrackHeight = 30.0;
    static constexpr double kMinLaneHeight = 50.0;
    static constexpr double kMaxLaneHeight = 120.0;
    static constexpr double kDefaultLaneHeight = 80.0;
    static constexpr double kResizeHandleHeight = 4.0;
};

} // namespace OpenDaw
