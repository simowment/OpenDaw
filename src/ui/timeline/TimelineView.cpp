#include "TimelineView.h"
#include <QColorDialog>
#include "engine/LooperEngine.h"
#include "AutomationLaneItem.h"
#include "AutomationLaneHeader.h"
#include "AutomationPointItem.h"
#include "utils/ThemeManager.h"
#include "utils/IconFont.h"
#include "engine/PatternManager.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <QInputDialog>
#include <QSettings>
#include <QPushButton>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneContextMenuEvent>
#include <QMimeData>
#include <QUrl>
#include <QFileInfo>
#include <QSet>
#include <QScrollBar>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QCoreApplication>
#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QDebug>
#include <QLineF>
#include <QGuiApplication>
#include <cmath>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace OpenDaw {

// ── TimelineScene ───────────────────────────────────────────────────────────

TimelineScene::TimelineScene(QObject* parent) : QGraphicsScene(parent) {}

void TimelineScene::cancelBackgroundDrag()
{
    backgroundDragCandidate_ = false;
    backgroundDragging_ = false;
}

void TimelineScene::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
    if (!event->mimeData()->hasUrls()) return;

    static const QSet<QString> kSupportedExts = {
        ".wav", ".mp3", ".flac", ".ogg", ".aiff", ".aif",
        ".mid", ".midi"
    };
    for (const auto& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        QString ext = QFileInfo(url.toLocalFile()).suffix().toLower();
        if (kSupportedExts.contains("." + ext)) {
            event->acceptProposedAction();
            return;
        }
    }
}

void TimelineScene::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void TimelineScene::dropEvent(QGraphicsSceneDragDropEvent* event)
{
    if (!event->mimeData()->hasUrls()) return;

    double xOffset = 0.0;
    for (const auto& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        QString path = url.toLocalFile();
        QPointF pos = event->scenePos();
        emit fileDropped(path, pos.x() + xOffset, int(pos.y()));

        juce::AudioFormatManager fmtMgr;
        fmtMgr.registerBasicFormats();
        juce::File f(path.toStdString());
        if (auto reader = std::unique_ptr<juce::AudioFormatReader>(fmtMgr.createReaderFor(f))) {
            double durationSecs = double(reader->lengthInSamples) / reader->sampleRate;
            xOffset += durationSecs * 40.0;
        } else {
            xOffset += 200.0;
        }
    }
    event->acceptProposedAction();
}

bool TimelineScene::toolTakesPress(QGraphicsSceneMouseEvent* event) const
{
    const auto tool = activeEditTool();
    if (event->button() != Qt::LeftButton
        || (tool != EditTool::Range && tool != EditTool::Razor && tool != EditTool::Eraser))
        return false;
    // Automation and take lanes keep their own editing.
    for (auto* item : items(event->scenePos()))
        if (dynamic_cast<AutomationPointItem*>(item) || dynamic_cast<AutomationLaneItem*>(item)
            || dynamic_cast<TakeLaneItem*>(item))
            return false;
    return true;
}

void TimelineScene::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    if (toolTakesPress(event)) {
        toolPressed_ = true;
        toolDragging_ = false;
        toolStartScenePos_ = event->scenePos();
        backgroundDragCandidate_ = false;
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        auto hitItems = items(event->scenePos());
        bool hitInteractive = false;
        for (auto* item : hitItems) {
            if (dynamic_cast<ClipItem*>(item) ||
                dynamic_cast<AutomationPointItem*>(item) ||
                dynamic_cast<AutomationLaneItem*>(item) ||
                dynamic_cast<TakeLaneItem*>(item) ||
                item->type() == PatternBlockItem::Type)
            { hitInteractive = true; break; }
        }
        backgroundDragCandidate_ = !hitInteractive;
        backgroundDragging_ = false;
        if (backgroundDragCandidate_)
            backgroundDragStartScenePos_ = event->scenePos();
    }
    QGraphicsScene::mousePressEvent(event);
}

void TimelineScene::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
    if (toolPressed_) {
        if (!toolDragging_ && activeEditTool() == EditTool::Range
            && QLineF(toolStartScenePos_, event->scenePos()).length() >= 4.0) {
            toolDragging_ = true;
            emit toolDragStarted(toolStartScenePos_);
        }
        if (toolDragging_)
            emit toolDragUpdated(toolStartScenePos_, event->scenePos());
        event->accept();
        return;
    }
    if (backgroundDragCandidate_) {
        if (!backgroundDragging_) {
            constexpr double dragThresholdPixels = 5.0;
            if (QLineF(backgroundDragStartScenePos_, event->scenePos()).length() >= dragThresholdPixels) {
                backgroundDragging_ = true;
                emit backgroundDragStarted(backgroundDragStartScenePos_);
            }
        }

        if (backgroundDragging_)
            emit backgroundDragUpdated(backgroundDragStartScenePos_, event->scenePos());
    }

    QGraphicsScene::mouseMoveEvent(event);
}

void TimelineScene::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    if (toolPressed_ && event->button() == Qt::LeftButton) {
        toolPressed_ = false;
        if (toolDragging_)
            emit toolDragFinished(toolStartScenePos_, event->scenePos());
        else
            emit toolClicked(event->scenePos(), event->modifiers());
        toolDragging_ = false;
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && backgroundDragCandidate_) {
        if (backgroundDragging_)
            emit backgroundDragFinished(backgroundDragStartScenePos_, event->scenePos());
        else
            emit backgroundClicked(event->scenePos().x(), event->scenePos().y());
    }

    backgroundDragCandidate_ = false;
    backgroundDragging_ = false;
    QGraphicsScene::mouseReleaseEvent(event);
}

void TimelineScene::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
    if (toolTakesPress(event)) {
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        auto hitItems = items(event->scenePos());
        bool hitInteractive = false;
        for (auto* item : hitItems) {
            if (dynamic_cast<ClipItem*>(item) ||
                dynamic_cast<AutomationPointItem*>(item) ||
                dynamic_cast<AutomationLaneItem*>(item) ||
                dynamic_cast<TakeLaneItem*>(item) ||
                item->type() == PatternBlockItem::Type)
            { hitInteractive = true; break; }
        }
        if (!hitInteractive) {
            emit emptyAreaDoubleClicked(event->scenePos().x(), event->scenePos().y());
            event->accept();
            return;
        }
    }
    QGraphicsScene::mouseDoubleClickEvent(event);
}

void TimelineScene::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
    auto hitItems = items(event->scenePos());
    bool hitInteractive = false;
    for (auto* item : hitItems) {
        if (dynamic_cast<ClipItem*>(item) ||
            dynamic_cast<AutomationPointItem*>(item) ||
            dynamic_cast<AutomationLaneItem*>(item) ||
            dynamic_cast<TakeLaneItem*>(item) ||
            item->type() == PatternBlockItem::Type)
        { hitInteractive = true; break; }
    }
    if (!hitInteractive) {
        emit backgroundRightClicked(event->scenePos(), event->screenPos());
        event->accept();
        return;
    }
    QGraphicsScene::contextMenuEvent(event);
}

// ── TimelineView ────────────────────────────────────────────────────────────

TimelineView::TimelineView(EditManager* editMgr, QWidget* parent)
    : QWidget(parent), editMgr_(editMgr)
{
    setAccessibleName("Timeline View");
    auto& theme = ThemeManager::instance().current();
    qDebug() << "[TimelineView] ctor: theme loaded";

    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    // ── Top row: header corner + ruler ──
    auto* topRow = new QWidget(this);
    topRowLayout_ = new QHBoxLayout(topRow);
    topRowLayout_->setContentsMargins(0, 0, 0, 0);
    topRowLayout_->setSpacing(0);

    headerCorner_ = new QWidget(topRow);
    headerCorner_->setFixedSize(HEADER_WIDTH, 28);
    headerCorner_->setAutoFillBackground(true);
    QPalette cornerPal;
    cornerPal.setColor(QPalette::Window, theme.surface);
    headerCorner_->setPalette(cornerPal);

    auto* cornerLayout = new QHBoxLayout(headerCorner_);
    cornerLayout->setContentsMargins(4, 2, 4, 2);
    cornerLayout->setSpacing(2);

    const int iconSz = 14;
    const QFont faFont = icons::fontAudio(iconSz);
    const QFont miFont = icons::materialIcons(iconSz);

    QString cornerBtnStyle = QString(
        "QPushButton { background: transparent; color: %1; border: 1px solid transparent; "
        "border-radius: 4px; padding: 2px; }"
        "QPushButton:hover { background: %2; border: 1px solid %3; }"
        "QPushButton:pressed { background: %4; }")
        .arg(theme.accentLight.name(), theme.surfaceLight.name(),
             theme.border.name(), theme.surface.name());

    auto* addAudioBtn = new QPushButton(headerCorner_);
    addAudioBtn->setAccessibleName("Add Audio Track");
    addAudioBtn->setToolTip("Add Audio Track");
    addAudioBtn->setIcon(icons::glyphIcon(faFont, icons::fa::Waveform, theme.accentLight, iconSz));
    addAudioBtn->setIconSize(QSize(iconSz, iconSz));
    addAudioBtn->setFixedSize(24, 24);
    addAudioBtn->setStyleSheet(cornerBtnStyle);
    connect(addAudioBtn, &QPushButton::clicked, this, [this]() {
        editMgr_->addAudioTrack();
    });
    cornerLayout->addWidget(addAudioBtn);

    auto* addMidiBtn = new QPushButton(headerCorner_);
    addMidiBtn->setAccessibleName("Add MIDI Track");
    addMidiBtn->setToolTip("Add MIDI Track");
    addMidiBtn->setIcon(icons::glyphIcon(faFont, icons::fa::Keyboard, theme.accentLight, iconSz));
    addMidiBtn->setIconSize(QSize(iconSz, iconSz));
    addMidiBtn->setFixedSize(24, 24);
    addMidiBtn->setStyleSheet(cornerBtnStyle);
    connect(addMidiBtn, &QPushButton::clicked, this, [this]() {
        editMgr_->addMidiTrack();
        // An empty channel track is hidden in the playlist (FL style): say where it went.
        if (patternMgr_ && !showChannelTracks_)
            emit statusMessage("Added a channel to the Channel Rack (F6). Channel tracks are hidden in the "
                               "playlist; View > Show Channel Tracks shows them.", 6000);
    });
    cornerLayout->addWidget(addMidiBtn);

    auto* addFolderBtn = new QPushButton(headerCorner_);
    addFolderBtn->setAccessibleName("Add Folder");
    addFolderBtn->setToolTip("Add Folder");
    addFolderBtn->setIcon(icons::glyphIcon(miFont, icons::mi::CreateNewFolder, theme.accentLight, iconSz));
    addFolderBtn->setIconSize(QSize(iconSz, iconSz));
    addFolderBtn->setFixedSize(24, 24);
    addFolderBtn->setStyleSheet(cornerBtnStyle);
    connect(addFolderBtn, &QPushButton::clicked, this, [this]() {
        editMgr_->addFolder("New Folder");
    });
    cornerLayout->addWidget(addFolderBtn);

    cornerLayout->addStretch();
    topRowLayout_->addWidget(headerCorner_);

    ruler_ = new TimeRuler(topRow);
    ruler_->setSnapFunction([this](double beat) { return snapper_.snapBeat(beat); });
    topRowLayout_->addWidget(ruler_, 1);
    qDebug() << "[TimelineView] ctor: ruler created";

    outerLayout->addWidget(topRow);

    // ── Marker/Tempo lane (toggleable) ──
    markerTempoRow_ = new QWidget(this);
    auto* mtLayout = new QHBoxLayout(markerTempoRow_);
    mtLayout->setContentsMargins(0, 0, 0, 0);
    mtLayout->setSpacing(0);

    auto* mtLabel = new QWidget(markerTempoRow_);
    mtLabel->setFixedSize(HEADER_WIDTH, 70);
    mtLabel->setAutoFillBackground(true);
    QPalette mtPal;
    mtPal.setColor(QPalette::Window, theme.surface);
    mtLabel->setPalette(mtPal);
    mtLayout->addWidget(mtLabel);

    markerTempoLane_ = new MarkerTempoLane(editMgr_, &snapper_, markerTempoRow_);
    mtLayout->addWidget(markerTempoLane_, 1);

    markerTempoRow_->setVisible(false);
    outerLayout->addWidget(markerTempoRow_);

    // ── Video track lane (toggleable) ──
    videoRow_ = new QWidget(this);
    auto* vtLayout = new QHBoxLayout(videoRow_);
    vtLayout->setContentsMargins(0, 0, 0, 0);
    vtLayout->setSpacing(0);

    auto* vtLabel = new QWidget(videoRow_);
    vtLabel->setFixedSize(HEADER_WIDTH, 100);
    vtLabel->setAutoFillBackground(true);
    QPalette vtPal;
    vtPal.setColor(QPalette::Window, theme.surface);
    vtLabel->setPalette(vtPal);

    auto* vtLabelLayout = new QVBoxLayout(vtLabel);
    vtLabelLayout->setContentsMargins(8, 4, 4, 4);
    auto* vtTitle = new QLabel("Video", vtLabel);
    vtTitle->setAccessibleName("Video Track Label");
    vtTitle->setStyleSheet(QString("color: %1; font-size: 11px; font-weight: bold;")
        .arg(theme.text.name()));
    vtLabelLayout->addWidget(vtTitle);
    vtLabelLayout->addStretch();

    vtLayout->addWidget(vtLabel);

    videoLane_ = new VideoTrackLane(editMgr_, videoRow_);
    vtLayout->addWidget(videoLane_, 1);

    videoRow_->setVisible(false);
    outerLayout->addWidget(videoRow_);

    // ── Body row: track headers (left) + graphics view (right) ──
    auto* bodyRow = new QWidget(this);
    bodyLayout_ = new QHBoxLayout(bodyRow);
    bodyLayout_->setContentsMargins(0, 0, 0, 0);
    bodyLayout_->setSpacing(0);

    // Track header panel
    headerScrollArea_ = new QScrollArea(bodyRow);
    headerScrollArea_->setFixedWidth(HEADER_WIDTH);
    headerScrollArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    headerScrollArea_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    headerScrollArea_->setFrameStyle(QFrame::NoFrame);
    headerScrollArea_->setWidgetResizable(true);
    headerScrollArea_->setStyleSheet(
        QString("QScrollArea { background: %1; border: none; }")
            .arg(theme.surface.name()));

    headerContainer_ = new QWidget();
    headerContainer_->setAutoFillBackground(true);
    QPalette hcPal;
    hcPal.setColor(QPalette::Window, theme.surface);
    headerContainer_->setPalette(hcPal);
    headerVLayout_ = new QVBoxLayout(headerContainer_);
    headerVLayout_->setContentsMargins(0, 0, 0, 0);
    // A 1px gap between headers: each header is 1px shorter than its row in
    // the timeline so the two columns stay lined up.
    headerVLayout_->setSpacing(1);
    headerVLayout_->setAlignment(Qt::AlignTop);

    // The pattern lanes' header always comes first (hidden without lanes).
    patternLaneHeader_ = new PatternLaneHeader(headerContainer_);
    patternLaneHeader_->setVisible(false);
    headerVLayout_->addWidget(patternLaneHeader_);
    connect(patternLaneHeader_, &PatternLaneHeader::laneMenuRequested,
            this, [this](int lane, QPoint globalPos) {
                double x = 0.0;
                if (editMgr_ && editMgr_->edit())
                    x = editMgr_->edit()->tempoSequence.toBeats(editMgr_->transport().getPosition()).inBeats()
                        * pixelsPerBeat_;
                showLaneMenu(lane, x, globalPos);
            });
    connect(patternLaneHeader_, &PatternLaneHeader::muteToggled, this, [this](int lane, bool muted) {
        deferLaneEdit([lane, muted](PatternManager& pm) { pm.setPlaylistLaneMuted(lane, muted); });
    });
    connect(patternLaneHeader_, &PatternLaneHeader::soloToggled, this, [this](int lane, bool solo) {
        deferLaneEdit([lane, solo](PatternManager& pm) { pm.setPlaylistLaneSolo(lane, solo); });
    });
    connect(patternLaneHeader_, &PatternLaneHeader::renameRequested, this, [this](int lane, const QString& name) {
        deferLaneEdit([lane, name](PatternManager& pm) { pm.setPlaylistLaneName(lane, name); });
    });
    connect(patternLaneHeader_, &PatternLaneHeader::colourRequested, this, [this](int lane) {
        QTimer::singleShot(0, this, [this, lane]() { chooseLaneColour(lane); });
    });
    showChannelTracks_ = QSettings().value(QString::fromLatin1(playlist::kShowChannelTracksKey), false).toBool();

    headerScrollArea_->setWidget(headerContainer_);
    qDebug() << "[TimelineView] ctor: header container created";
    bodyLayout_->addWidget(headerScrollArea_);

    // Timeline graphics view
    scene_ = new TimelineScene(this);
    graphicsView_ = new QGraphicsView(scene_, bodyRow);
    graphicsView_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    graphicsView_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    graphicsView_->setDragMode(QGraphicsView::NoDrag);
    graphicsView_->setAcceptDrops(true);
    graphicsView_->setRenderHint(QPainter::Antialiasing, true);
    graphicsView_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    graphicsView_->setBackgroundBrush(theme.background);
    graphicsView_->setFocusPolicy(Qt::StrongFocus);
    graphicsView_->viewport()->setFocusPolicy(Qt::StrongFocus);
    graphicsView_->installEventFilter(this);
    graphicsView_->viewport()->installEventFilter(this);
    headerScrollArea_->installEventFilter(this);
    headerScrollArea_->viewport()->installEventFilter(this);
    bodyLayout_->addWidget(graphicsView_, 1);
    qDebug() << "[TimelineView] ctor: graphics view created";

    outerLayout->addWidget(bodyRow, 1);

    // Playhead line
    playheadLine_ = scene_->addLine(0, 0, 0, 2000, QPen(theme.playhead, 1.5));
    playheadLine_->setZValue(100);

    // Loop region overlay on the scene (behind playhead, in front of clips)
    {
        // Faint: the ruler already marks the loop; the lanes only need a hint.
        QColor loopColor = theme.accent;
        loopColor.setAlpha(10);
        loopOverlayItem_ = scene_->addRect(0, 0, 0, 0, Qt::NoPen, loopColor);
        loopOverlayItem_->setZValue(90);
        loopOverlayItem_->setVisible(false);
    }
    qDebug() << "[TimelineView] ctor: playhead and loop overlay created";

    // Sync ruler scroll with graphics view horizontal scroll, and expand scene if near edge
    connect(graphicsView_->horizontalScrollBar(), &QScrollBar::valueChanged,
            this, [this](int val) {
                ruler_->setScrollX(val);
                if (markerTempoLane_) markerTempoLane_->setScrollX(val);
                if (videoLane_) videoLane_->setScrollX(val);
                QRectF sr = scene_->sceneRect();
                double viewRight = val + graphicsView_->viewport()->width();
                if (viewRight > sr.width() - 200.0) {
                    double newWidth = sr.width() + 800.0;
                    scene_->setSceneRect(0, 0, newWidth, sr.height());
                }
            });

    // Sync track header vertical scroll with timeline vertical scroll
    connect(graphicsView_->verticalScrollBar(), &QScrollBar::valueChanged,
            this, &TimelineView::syncHeaderScroll);
    // Either range changing (scene height, window size, the horizontal
    // scrollbar showing) can leave the headers short of the timeline.
    connect(graphicsView_->verticalScrollBar(), &QScrollBar::rangeChanged,
            this, &TimelineView::syncHeaderScroll);
    connect(headerScrollArea_->verticalScrollBar(), &QScrollBar::rangeChanged,
            this, &TimelineView::syncHeaderScroll);

    // Ruler click -> snap to grid, then set transport position
    connect(ruler_, &TimeRuler::positionClicked, this, [this](double beat) {
        if (!editMgr_ || !editMgr_->edit()) return;
        beat = snapper_.snapBeat(beat);
        if (beat < 0) beat = 0;
        auto& ts = editMgr_->edit()->tempoSequence;
        auto time = ts.toTime(tracktion::BeatPosition::fromBeats(beat));
        editMgr_->seek(time);
        // FL: clicking the playlist's ruler switches to Song mode. In Pattern
        // mode Play loops the current pattern and the song playhead never
        // moves, so the playlist would look stuck.
        if (patternMgr_ && patternMgr_->mode() == PatternManager::Mode::Pattern)
            patternMgr_->setMode(PatternManager::Mode::Song);
    });

    connect(ruler_, &TimeRuler::positionDragged, this, [this](double beat) {
        if (!editMgr_ || !editMgr_->edit()) return;
        if (beat < 0) beat = 0;
        auto& ts = editMgr_->edit()->tempoSequence;
        auto time = ts.toTime(tracktion::BeatPosition::fromBeats(beat));
        editMgr_->seek(time);
    });

    // Loop region handle drag -> update transport loop points
    connect(ruler_, &TimeRuler::loopRegionChanged, this,
            [this](double inBeat, double outBeat) {
                applyLoopRegionToTransport(inBeat, outBeat);
            });

    // Right-click "Set Loop In/Out Here" on ruler
    connect(ruler_, &TimeRuler::loopInRequested, this, [this](double beat) {
        beat = snapper_.snapBeat(beat);
        double outBeat = ruler_->loopOutBeat();
        if (beat >= outBeat) outBeat = beat + editMgr_->getTimeSigNumerator();
        ruler_->setLoopRegion(beat, outBeat);
        applyLoopRegionToTransport(beat, outBeat);
    });

    connect(ruler_, &TimeRuler::loopOutRequested, this, [this](double beat) {
        beat = snapper_.snapBeat(beat);
        double inBeat = ruler_->loopInBeat();
        if (beat <= inBeat) inBeat = std::max(0.0, beat - editMgr_->getTimeSigNumerator());
        ruler_->setLoopRegion(inBeat, beat);
        applyLoopRegionToTransport(inBeat, beat);
    });
    qDebug() << "[TimelineView] ctor: ruler connections done";

    // Scene drop -> add audio clip
    connect(scene_, &TimelineScene::fileDropped,
            this, &TimelineView::handleFileDrop);

    // Click on timeline blank area -> clear track selection
    connect(scene_, &TimelineScene::backgroundClicked,
            this, [this](double x, double y) {
                // The Pen tool places the current pattern on an empty lane.
                if (inPatternSection(y) && activeEditTool() == EditTool::Pen) {
                    placeCurrentPatternAt(x, patternLaneAtSceneY(y));
                    return;
                }
                selectTrack(nullptr);
                clearTimeSelection();
            });

    connect(scene_, &TimelineScene::backgroundDragStarted,
            this, &TimelineView::handleBackgroundDragStarted);
    connect(scene_, &TimelineScene::backgroundDragUpdated,
            this, &TimelineView::handleBackgroundDragUpdated);
    connect(scene_, &TimelineScene::backgroundDragFinished,
            this, &TimelineView::handleBackgroundDragFinished);

    connect(scene_, &TimelineScene::toolDragStarted,
            this, [this](QPointF start) { beginTimeSelection(start); });
    connect(scene_, &TimelineScene::toolDragUpdated,
            this, [this](QPointF, QPointF current) { updateTimeSelection(current); });
    connect(scene_, &TimelineScene::toolDragFinished,
            this, [this](QPointF, QPointF end) {
                updateTimeSelection(end);
                if (selection_.endBeat - selection_.startBeat < 1e-6)
                    clearTimeSelection();
            });
    connect(scene_, &TimelineScene::toolClicked, this, &TimelineView::handleToolClick);
    qDebug() << "[TimelineView] ctor: scene connections done";

    // Double-click on empty area -> create blank MIDI clip on MIDI tracks
    connect(scene_, &TimelineScene::emptyAreaDoubleClicked,
            this, &TimelineView::handleEmptyAreaDoubleClick);

    // Right-click on empty area -> timeline context menu
    connect(scene_, &TimelineScene::backgroundRightClicked,
            this, [this](QPointF scenePos, QPoint screenPos) {
                if (inPatternSection(scenePos.y())) {
                    showLaneMenu(patternLaneAtSceneY(scenePos.y()), scenePos.x(), screenPos);
                    return;
                }
                QMenu menu;
                menu.setAccessibleName("Timeline Context Menu");

                if (selection_.active && selectionItem_
                    && selectionItem_->rect().contains(scenePos)) {
                    menu.addAction("Delete Selection", [this]() { deleteTimeSelection(false); });
                    menu.addAction("Ripple Delete Selection (Shift+Delete)",
                                   [this]() { deleteTimeSelection(true); });
                    menu.addAction("Split at Selection Edges (S)",
                                   [this]() { splitSelectedClipsAtPlayhead(); });
                    menu.addAction("Copy Selection", [this]() { copySelectedClips(); });
                    menu.addAction("Cut Selection", [this]() { cutSelectedClips(); });
                    menu.addAction(editMgr_->isPunchEnabled() ? "Set Punch Range to Selection"
                                                              : "Loop Selection",
                                   [this]() { loopTimeSelection(); });
                    menu.addSeparator();
                }

                int trackIdx = trackIndexAtSceneY(scenePos.y());
                auto tracks = getVisibleTracks();
                te::AudioTrack* clickedTrack = (trackIdx >= 0 && trackIdx < tracks.size())
                                                ? tracks[trackIdx] : nullptr;

                menu.addAction("Add Audio Track", [this]() {
                    editMgr_->addAudioTrack();
                });
                menu.addAction("Add MIDI Track", [this]() {
                    editMgr_->addMidiTrack();
                    if (patternMgr_ && !showChannelTracks_)
                        emit statusMessage("Added a channel to the Channel Rack (F6). Channel tracks are hidden "
                                           "in the playlist; View > Show Channel Tracks shows them.", 6000);
                });
                // The actions run after menu.exec() (and some after a nested
                // message box): the track may be gone by then (an agent tool
                // call, an undo), so they hold it weakly and re-check.
                const juce::WeakReference<te::Selectable> clickedRef(clickedTrack);
                auto liveTrack = [](const juce::WeakReference<te::Selectable>& ref) {
                    return dynamic_cast<te::AudioTrack*>(ref.get());
                };
                menu.addAction("Add Folder", [this, clickedRef, liveTrack]() {
                    editMgr_->addFolder("New Folder", liveTrack(clickedRef));
                });
                if (trackIdx >= 0 && trackIdx < tracks.size()) {
                    auto* track = tracks[trackIdx];
                    const juce::WeakReference<te::Selectable> trackRef(track);
                    bool isMidi = editMgr_->isMidiTrack(track);

                    menu.addSeparator();
                    if (isMidi) {
                        double beat = snapper_.snapBeat(scenePos.x() / pixelsPerBeat_);
                        if (beat < 0) beat = 0;
                        double beatsPerBar = editMgr_->getTimeSigNumerator();
                        double barBeat = std::floor(beat / beatsPerBar) * beatsPerBar;

                        menu.addAction("Create Empty MIDI Clip Here", [this, trackRef, liveTrack, barBeat, beatsPerBar]() {
                            auto* track = liveTrack(trackRef);
                            if (!track) return;
                            auto* clip = editMgr_->addMidiClipToTrack(*track, barBeat, beatsPerBar);
                            rebuildClips();
                            if (clip)
                                emit editMgr_->midiClipDoubleClicked(clip);
                        });
                    }
                    if (!editMgr_->isTrackFrozen(track)) {
                        menu.addAction("Bounce Track to Audio", [this, trackRef, liveTrack]() {
                            if (!liveTrack(trackRef)) return;
                            QMessageBox confirmDlg(this);
                            confirmDlg.setWindowTitle("Bounce Track");
                            confirmDlg.setText(
                                "This will render the track with all effects applied "
                                "and replace its contents with the rendered audio.\n\n"
                                "Existing clips and effects will be removed.");
                            confirmDlg.setInformativeText("Continue?");
                            confirmDlg.setStandardButtons(
                                QMessageBox::Yes | QMessageBox::No);
                            confirmDlg.setDefaultButton(QMessageBox::No);
                            confirmDlg.setIcon(QMessageBox::Question);
                            if (confirmDlg.exec() == QMessageBox::Yes) {
                                auto* track = liveTrack(trackRef);   // may have gone meanwhile
                                if (!track) return;
                                bool ok = editMgr_->bounceTrackToAudio(*track);
                                if (ok) rebuildClips();
                            }
                        });
                    }

                    // Folder assignment submenu
                    auto folders = editMgr_->getFolders();
                    if (!folders.isEmpty() || editMgr_->getTrackFolderId(track) > 0) {
                        auto* folderMenu = menu.addMenu("Move to Folder");
                        folderMenu->setAccessibleName("Move to Folder Menu");
                        int currentFolderId = editMgr_->getTrackFolderId(track);
                        if (currentFolderId > 0) {
                            folderMenu->addAction("Root Level (No Folder)", [this, trackRef, liveTrack]() {
                                auto* track = liveTrack(trackRef);
                                if (!track) return;
                                editMgr_->moveTrackToFolder(track, 0);
                                emit editMgr_->tracksChanged();
                            });
                            folderMenu->addSeparator();
                        }
                        for (auto& f : folders) {
                            if (f.id == currentFolderId) continue;
                            folderMenu->addAction(f.name, [this, trackRef, liveTrack, fid = f.id]() {
                                auto* track = liveTrack(trackRef);
                                if (!track) return;
                                editMgr_->moveTrackToFolder(track, fid);
                                emit editMgr_->tracksChanged();
                            });
                        }
                    }

                    menu.addAction("Remove Track", [this, trackRef, liveTrack]() {
                        auto* track = liveTrack(trackRef);
                        if (!track) return;
                        auto answer = QMessageBox::question(
                            this, "Remove Track",
                            QString("Remove track \"%1\" and all its clips?")
                                .arg(QString::fromStdString(track->getName().toStdString())),
                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                        if (answer != QMessageBox::Yes) return;
                        if (auto* still = liveTrack(trackRef))   // may have gone meanwhile
                            editMgr_->removeTrack(still);
                    });
                }

                menu.exec(screenPos);
            });

    // Playhead animation
    connect(&playheadTimer_, &QTimer::timeout,
            this, &TimelineView::updatePlayhead);
    playheadTimer_.start(33);
    qDebug() << "[TimelineView] ctor: playhead timer started";

    snapper_.setBpm(editMgr_->getBpm());
    snapper_.setTimeSig(editMgr_->getTimeSigNumerator(),
                        editMgr_->getTimeSigDenominator());

    connect(editMgr_, &EditManager::aboutToChangeEdit, this, [this]() {
        qDebug() << "[TimelineView] aboutToChangeEdit - clearing widgets";
        clearMidiClipDrawPreview();
        cleanupAutomationItems();
        cleanupTakeLaneItems();
        clearTimeSelection();
        rangeClipboard_ = {};

        for (auto* h : takeLaneHeaders_) {
            headerVLayout_->removeWidget(h);
            delete h;
        }
        takeLaneHeaders_.clear();

        for (auto* h : automationLaneHeaders_) {
            headerVLayout_->removeWidget(h);
            delete h;
        }
        automationLaneHeaders_.clear();

        for (auto* h : folderHeaders_) {
            headerVLayout_->removeWidget(h);
            delete h;
        }
        folderHeaders_.clear();

        for (auto* h : trackHeaders_) {
            headerVLayout_->removeWidget(h);
            delete h;
        }
        trackHeaders_.clear();

        orderedHeaders_.clear();

        for (auto* item : clipItems_) scene_->removeItem(item);
        qDeleteAll(clipItems_);
        clipItems_.clear();
        for (auto* item : patternBlockItems_) scene_->removeItem(item);
        qDeleteAll(patternBlockItems_);
        patternBlockItems_.clear();
        patternBlocks_.clear();
        pendingSelectedPlacements_.clear();
        previewCache_.clear();
        shownPatternKey_.clear();
        stashedRows_.clear();

        layout_.clear();
        folderDividers_.clear();
        editStamp_.detach();
        shownStamp_ = 0;
    });
    qDebug() << "[TimelineView] ctor: edit signals connected";

    connect(editMgr_, &EditManager::tracksChanged,
            this, &TimelineView::onTracksChanged);
    connect(editMgr_, &EditManager::editChanged,
            this, &TimelineView::onEditChanged);
    connect(editMgr_, &EditManager::routingChanged,
            this, &TimelineView::rebuildTrackHeaders, Qt::QueuedConnection);
    connect(editMgr_, &EditManager::punchChanged,
            this, [this](bool) { syncLoopStateFromTransport(); });
    // A loop recording that made several takes opens the track's take lanes.
    connect(editMgr_, &EditManager::takesChanged,
            this, [this](te::AudioTrack* track, int newTakes) {
                const auto id = track ? track->itemID : te::EditItemID();
                QTimer::singleShot(0, this, [this, id, newTakes]() {
                    if (newTakes > 1) {
                        auto visTracks = getVisibleTracks();
                        for (int i = 0; i < visTracks.size() && i < int(layout_.size()); ++i)
                            if (visTracks[i]->itemID == id)
                                layout_[i].takesVisible = true;
                    }
                    rebuildLayout();
                    rebuildClips();
                    rebuildTrackHeaders();
                });
            });

    qDebug() << "[TimelineView] ctor: calling onTracksChanged";
    onTracksChanged();

}

void TimelineView::setPixelsPerBeat(double ppb)
{
    pixelsPerBeat_ = std::clamp(ppb, 5.0, 200.0);
    ruler_->setPixelsPerBeat(pixelsPerBeat_);
    if (markerTempoLane_) markerTempoLane_->setPixelsPerBeat(pixelsPerBeat_);
    if (videoLane_) videoLane_->setPixelsPerBeat(pixelsPerBeat_);
    rebuildClips();
}

void TimelineView::setTrackHeight(double h)
{
    double minH = 24.0;
    for (int i = 0; i < static_cast<int>(trackHeaders_.size()); ++i) {
        if (i < static_cast<int>(layout_.size()) && layout_[i].collapsed) continue;
        minH = std::max(minH, double(trackHeaders_[i]->minimumSizeHint().height()));
    }
    trackHeight_ = std::clamp(h, minH, 250.0);
    rebuildClips();
    rebuildTrackHeaders();
}

void TimelineView::zoomIn()      { setPixelsPerBeat(pixelsPerBeat_ * 1.3); }
void TimelineView::zoomOut()     { setPixelsPerBeat(pixelsPerBeat_ / 1.3); }
void TimelineView::zoomVerticalIn()  { setTrackHeight(trackHeight_ * 1.2); }
void TimelineView::zoomVerticalOut() { setTrackHeight(trackHeight_ / 1.2); }

bool TimelineView::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == graphicsView_ || watched == graphicsView_->viewport()) {
        if (event->type() == QEvent::MouseButtonPress) {
            graphicsView_->setFocus(Qt::MouseFocusReason);

            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            if (mouseEvent->button() == Qt::LeftButton) {
                QPointF scenePos = graphicsView_->mapToScene(mouseEvent->pos());
                for (auto* handle : laneResizeHandles_) {
                    if (handle->contains(handle->mapFromScene(scenePos))) {
                        int trackIdx = handle->data(0).toInt();
                        if (trackIdx >= 0 && trackIdx < static_cast<int>(layout_.size())) {
                            laneResizing_ = true;
                            laneResizeTrackIndex_ = trackIdx;
                            laneResizeStartHeight_ = layout_[trackIdx].automationLaneHeight;
                            laneResizeStartY_ = scenePos.y();
                            graphicsView_->viewport()->setCursor(Qt::SizeVerCursor);
                            return true;
                        }
                    }
                }
            }
        }

        if (event->type() == QEvent::MouseMove && laneResizing_) {
            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            QPointF scenePos = graphicsView_->mapToScene(mouseEvent->pos());
            double delta = scenePos.y() - laneResizeStartY_;
            double newHeight = std::clamp(laneResizeStartHeight_ + delta, kMinLaneHeight, kMaxLaneHeight);
            if (laneResizeTrackIndex_ >= 0 && laneResizeTrackIndex_ < static_cast<int>(layout_.size())) {
                layout_[laneResizeTrackIndex_].automationLaneHeight = newHeight;
                rebuildLayout();
                rebuildClips();
                rebuildTrackHeaders();
            }
            return true;
        }

        if (event->type() == QEvent::MouseButtonRelease && laneResizing_) {
            laneResizing_ = false;
            laneResizeTrackIndex_ = -1;
            graphicsView_->viewport()->unsetCursor();
            return true;
        }

        if (event->type() == QEvent::Wheel) {
            auto* wheelEvent = static_cast<QWheelEvent*>(event);

            // Alt + wheel: track height (vertical zoom), keeping the track
            // under the cursor in place. Qt reports Alt+wheel as horizontal.
            if ((wheelEvent->modifiers() & Qt::AltModifier)
                && !(wheelEvent->modifiers() & Qt::ControlModifier)) {
                const QPoint delta = wheelEvent->angleDelta();
                const int d = delta.y() != 0 ? delta.y() : delta.x();
                if (d != 0) {
                    const double viewY = wheelEvent->position().y();
                    const int oldScrollY = graphicsView_->verticalScrollBar()->value();
                    const double rowsAtCursor = (oldScrollY + viewY) / trackHeight_;
                    setTrackHeight(trackHeight_ * std::pow(1.15, double(d) / 120.0));
                    graphicsView_->verticalScrollBar()->setValue(
                        static_cast<int>(std::round(rowsAtCursor * trackHeight_ - viewY)));
                }
                wheelEvent->accept();
                return true;
            }

            if (wheelEvent->modifiers() & Qt::ControlModifier) {
                const QPoint delta = wheelEvent->angleDelta();
                if (delta.y() != 0) {
                    const double viewX = wheelEvent->position().x();
                    const int oldScrollX = graphicsView_->horizontalScrollBar()->value();
                    const double beatAtCursor = (oldScrollX + viewX) / pixelsPerBeat_;

                    const double zoomSteps = static_cast<double>(delta.y()) / 120.0;
                    const double zoomFactor = std::pow(1.15, zoomSteps);
                    setPixelsPerBeat(pixelsPerBeat_ * zoomFactor);

                    const int newScrollX = static_cast<int>(
                        std::round(beatAtCursor * pixelsPerBeat_ - viewX));
                    graphicsView_->horizontalScrollBar()->setValue(newScrollX);
                }

                wheelEvent->accept();
                return true;
            }
        }

        if (event->type() == QEvent::KeyPress) {
            auto* keyEvent = static_cast<QKeyEvent*>(event);
            const auto mods = keyEvent->modifiers();
            if (keyEvent->key() == Qt::Key_Escape && isMidiClipDrawActive_) {
                scene_->cancelBackgroundDrag();
                clearMidiClipDrawPreview();
                keyEvent->accept();
                return true;
            }
            if (keyEvent->key() == Qt::Key_Escape && selection_.active) {
                clearTimeSelection();
                keyEvent->accept();
                return true;
            }
            if (keyEvent->key() == Qt::Key_Delete || keyEvent->key() == Qt::Key_Backspace) {
                // Shift+Delete ripples, as does Delete in ripple mode.
                deleteSelection(rippleEditing() || (mods & Qt::ShiftModifier));
                keyEvent->accept();
                return true;
            }
            if ((keyEvent->key() == Qt::Key_Left || keyEvent->key() == Qt::Key_Right)
                && (mods & Qt::AltModifier)) {
                nudgeSelection(keyEvent->key() == Qt::Key_Left ? -1 : 1, mods & Qt::ShiftModifier);
                keyEvent->accept();
                return true;
            }
            // 1-5 pick a tool: Smart, Range, Razor, Pen, Eraser.
            if (keyEvent->key() >= Qt::Key_1 && keyEvent->key() <= Qt::Key_5
                && !(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier))) {
                setEditTool(static_cast<EditTool>(keyEvent->key() - Qt::Key_1));
                keyEvent->accept();
                return true;
            }
            if (keyEvent->key() == Qt::Key_I && !(keyEvent->modifiers() & Qt::ControlModifier)) {
                setLoopInAtPlayhead();
                keyEvent->accept();
                return true;
            }
            if (keyEvent->key() == Qt::Key_O && !(keyEvent->modifiers() & Qt::ControlModifier)) {
                setLoopOutAtPlayhead();
                keyEvent->accept();
                return true;
            }
            if (keyEvent->key() == Qt::Key_A && (keyEvent->modifiers() & Qt::ControlModifier)) {
                selectAllClips();
                keyEvent->accept();
                return true;
            }
            if (keyEvent->key() == Qt::Key_A && selectedTrack_) {
                int trackIdx = -1;
                auto tracks = getVisibleTracks();
                for (int i = 0; i < tracks.size(); ++i) {
                    if (tracks[i] == selectedTrack_) { trackIdx = i; break; }
                }
                if (trackIdx >= 0 && trackIdx < static_cast<int>(layout_.size())) {
                    bool vis = !layout_[trackIdx].automationVisible;
                    toggleAutomation(selectedTrack_, vis);
                }
                keyEvent->accept();
                return true;
            }
        }
    }

    if (watched == headerScrollArea_ || watched == headerScrollArea_->viewport()) {
        if (event->type() == QEvent::Wheel) {
            QCoreApplication::sendEvent(graphicsView_->viewport(), event);
            return true;
        }
    }

    return QWidget::eventFilter(watched, event);
}

void TimelineView::onTransportPositionChanged()
{
    updatePlayhead();
}

void TimelineView::updateTempoDisplay()
{
    snapper_.setBpm(editMgr_->getBpm());
    snapper_.setTimeSig(editMgr_->getTimeSigNumerator(),
                        editMgr_->getTimeSigDenominator());
    ruler_->setBpm(editMgr_->getBpm());
    ruler_->setTimeSig(editMgr_->getTimeSigNumerator(),
                       editMgr_->getTimeSigDenominator());
}

bool TimelineView::trackHeadersMatchVisibleTracks() const
{
    const auto visible = getVisibleTracks();
    if (visible.size() != static_cast<int>(trackHeaders_.size()))
        return false;
    for (int i = 0; i < visible.size(); ++i) {
        const auto* h = trackHeaders_[size_t(i)];
        if (!h->trackAlive() || h->track() != visible[i])
            return false;
    }
    return true;
}

void TimelineView::onEditChanged()
{
    // Nested in onTracksChanged (something it called changed the edit): it
    // runs this again once it is done.
    if (insideTracksChanged_) {
        editChangedWhileInTracksChanged_ = true;
        return;
    }

    // A track went (or came) without tracksChanged: take the full path, which
    // retires the stale headers before anything reads their tracks.
    if (!trackHeadersMatchVisibleTracks()) {
        onTracksChanged();
        return;
    }

    updateTempoDisplay();

    // The editChanged that follows tracksChanged for the same operation:
    // the clips and headers already show this state.
    const auto stamp = editStamp_.sync(editMgr_->edit());
    if (stamp == shownStamp_) {
        syncLoopStateFromTransport();
        return;
    }

    rebuildClips();
    bool anySoloed = false;
    for (auto* t : editMgr_->getAudioTracks())
        if (t->isSolo(false)) { anySoloed = true; break; }
    for (auto* header : trackHeaders_)
        header->refresh(nullptr, anySoloed);
    syncLoopStateFromTransport();
    if (videoLane_ && videoLane_->hasVideo()) {
        videoLane_->refresh();
        videoLane_->forceRebuildFilmstrip();
    }
    shownStamp_ = editStamp_.sync(editMgr_->edit());
}

void TimelineView::onTracksChanged()
{
    if (insideTracksChanged_) return;
    insideTracksChanged_ = true;
    editChangedWhileInTracksChanged_ = false;

    auto tracks = editMgr_->getAudioTracks();
    bool selectedTrackStillExists = false;
    for (auto* track : tracks) {
        if (track == selectedTrack_) {
            selectedTrackStillExists = true;
            break;
        }
    }
    if (!selectedTrackStillExists && selectedTrack_ != nullptr) {
        selectedTrack_ = nullptr;
        emit trackSelected(nullptr);
    }

    updateTempoDisplay();
    // Row state for the current tracks, then the headers (stale ones retired
    // first), then the scene: once per change.
    rebuildLayout();
    syncTrackHeaders();
    rebuildClips();
    syncLoopStateFromTransport();
    if (videoLane_ && videoLane_->hasVideo()) {
        videoLane_->refresh();
        videoLane_->forceRebuildFilmstrip();
    }

    // Clean up display order to remove deleted track IDs (preserving folder entries)
    auto rawOrder = editMgr_->loadRawDisplayOrder();
    if (!rawOrder.isEmpty()) {
        auto currentTracks = editMgr_->getAudioTracks();
        std::unordered_set<uint64_t> liveIds;
        for (auto* t : currentTracks)
            liveIds.insert(t->itemID.getRawID());
        QStringList cleanedOrder;
        for (auto& entry : rawOrder) {
            if (entry.startsWith("f") || liveIds.count(entry.toULongLong()))
                cleanedOrder.append(entry);
        }
        if (cleanedOrder.size() != rawOrder.size())
            editMgr_->saveRawDisplayOrder(cleanedOrder);
    }

    // The cleanup only dropped ids of tracks that no longer exist, which
    // shows nothing different.
    shownStamp_ = editStamp_.sync(editMgr_->edit());
    insideTracksChanged_ = false;

    if (editChangedWhileInTracksChanged_) {
        editChangedWhileInTracksChanged_ = false;
        shownStamp_ = 0;   // that change may have come after the scene was built
        onEditChanged();
    }
}

void TimelineView::retireTrackHeader(TrackHeaderWidget* h)
{
    // Only cut header -> TimelineView connections (a bare disconnect() also
    // drops what Qt's accessibility cache relies on).
    disconnect(h, nullptr, this, nullptr);
    QObject::disconnect(editMgr_, nullptr, h, nullptr);
    // Drops the track and the meter now; the widget itself goes later, as it
    // may be inside one of its own handlers (freeze, rename, menus).
    h->detach();
    headerVLayout_->removeWidget(h);
    h->hide();
    h->deleteLater();
}

void TimelineView::retireFolderHeader(FolderHeaderWidget* h)
{
    disconnect(h, nullptr, this, nullptr);
    QObject::disconnect(editMgr_, nullptr, h, nullptr);
    headerVLayout_->removeWidget(h);
    h->hide();
    h->deleteLater();
}

FolderHeaderWidget* TimelineView::createFolderHeader(int folderId)
{
    auto* fh = new FolderHeaderWidget(folderId, editMgr_, headerContainer_);
    connect(fh, &FolderHeaderWidget::collapseToggled,
            this, [this](int, bool) {
                QTimer::singleShot(0, this, [this]() {
                    rebuildLayout();
                    rebuildClips();
                    rebuildTrackHeaders();
                });
            });
    connect(fh, &FolderHeaderWidget::dragStarted,
            this, &TimelineView::onFolderDragStarted);
    connect(fh, &FolderHeaderWidget::dragMoved,
            this, &TimelineView::onFolderDragMoved);
    // Queued: finishing the drag rebuilds the headers while the grip handle
    // is still inside its mouse-release event filter.
    connect(fh, &FolderHeaderWidget::dragFinished,
            this, &TimelineView::onFolderDragFinished, Qt::QueuedConnection);
    return fh;
}

TrackHeaderWidget* TimelineView::createTrackHeader(te::AudioTrack* track,
                                                   const TrackRoutingChoices& routing)
{
    auto* header = new TrackHeaderWidget(track, editMgr_, headerContainer_, &routing);
    connect(header, &TrackHeaderWidget::instrumentSelectRequested,
            this, &TimelineView::instrumentSelectRequested);
    // Queued: the split changes the tracks while this header's menu is open.
    connect(header, &TrackHeaderWidget::splitHandsRequested,
            this, &TimelineView::splitHandsRequested, Qt::QueuedConnection);
    connect(header, &TrackHeaderWidget::trackSelected,
            this, &TimelineView::selectTrack);
    connect(header, &TrackHeaderWidget::automationToggled,
            this, &TimelineView::toggleAutomation);
    connect(header, &TrackHeaderWidget::takesToggled,
            this, &TimelineView::toggleTakes);
    connect(header, &TrackHeaderWidget::collapseToggled,
            this, &TimelineView::toggleCollapse);
    connect(header, &TrackHeaderWidget::dragStarted,
            this, &TimelineView::onTrackDragStarted);
    connect(header, &TrackHeaderWidget::dragMoved,
            this, &TimelineView::onTrackDragMoved);
    connect(header, &TrackHeaderWidget::dragFinished,
            this, &TimelineView::onTrackDragFinished, Qt::QueuedConnection);
    return header;
}

void TimelineView::rebuildTrackHeaders()
{
    if (syncTrackHeaders())
        rebuildClips();
}

bool TimelineView::syncTrackHeaders()
{
    // Lane headers are few and hold their own track pointers: always rebuilt.
    for (auto* h : automationLaneHeaders_) {
        headerVLayout_->removeWidget(h);
        delete h;
    }
    automationLaneHeaders_.clear();
    for (auto* h : takeLaneHeaders_) {
        headerVLayout_->removeWidget(h);
        delete h;
    }
    takeLaneHeaders_.clear();
    orderedHeaders_.clear();

    if (!editMgr_ || !editMgr_->edit()) {
        for (auto* h : trackHeaders_) retireTrackHeader(h);
        trackHeaders_.clear();
        for (auto* h : folderHeaders_) retireFolderHeader(h);
        folderHeaders_.clear();
        return false;
    }

    const auto displayItems = shownDisplayItems();

    std::unordered_map<uint64_t, te::AudioTrack*> shownTracks;
    std::unordered_set<int> shownFolders;
    for (const auto& item : displayItems) {
        if (item.type == EditManager::DisplayItem::Folder)
            shownFolders.insert(item.folderId);
        else if (!(item.parentFolderId > 0 && editMgr_->isFolderCollapsed(item.parentFolderId)))
            shownTracks.emplace(item.track->itemID.getRawID(), item.track);
    }

    // Retire first: a header whose track is gone, hidden, replaced by another
    // object (undo) or of another kind stops before anything below runs.
    // Header track pointers are only compared here, never dereferenced.
    std::unordered_map<uint64_t, TrackHeaderWidget*> keptTracks;
    for (auto* h : trackHeaders_) {
        auto it = shownTracks.find(h->trackId());
        const bool keep = it != shownTracks.end()
            && h->trackAlive() && h->track() == it->second
            && h->kind() == trackWidgetKind(*editMgr_, it->second)
            && keptTracks.find(h->trackId()) == keptTracks.end();
        if (keep)
            keptTracks.emplace(h->trackId(), h);
        else
            retireTrackHeader(h);
    }
    trackHeaders_.clear();

    std::unordered_map<int, FolderHeaderWidget*> keptFolders;
    for (auto* fh : folderHeaders_) {
        if (shownFolders.count(fh->folderId()) && !keptFolders.count(fh->folderId()))
            keptFolders.emplace(fh->folderId(), fh);
        else
            retireFolderHeader(fh);
    }
    folderHeaders_.clear();

    // One device and bus query, and one solo scan, for every header.
    const auto routing = TrackRoutingChoices::query(*editMgr_);
    bool anySoloed = false;
    for (auto* t : editMgr_->getAudioTracks())
        if (t->isSolo(false)) { anySoloed = true; break; }

    std::vector<QWidget*> order;
    if (patternLaneHeader_) order.push_back(patternLaneHeader_);
    int trackLayoutIdx = 0;

    for (const auto& item : displayItems) {
        if (item.type == EditManager::DisplayItem::Folder) {
            FolderHeaderWidget* fh = nullptr;
            auto it = keptFolders.find(item.folderId);
            if (it != keptFolders.end()) {
                fh = it->second;
                keptFolders.erase(it);   // a folder listed twice gets a second header
                fh->refresh();
            } else {
                fh = createFolderHeader(item.folderId);
            }
            folderHeaders_.push_back(fh);
            order.push_back(fh);

            OrderedHeader oh;
            oh.isFolder = true;
            oh.folderId = item.folderId;
            oh.widget = fh;
            orderedHeaders_.push_back(oh);
            continue;
        }

        // Skip tracks hidden by collapsed parent folder
        if (item.parentFolderId > 0 && editMgr_->isFolderCollapsed(item.parentFolderId))
            continue;

        auto* track = item.track;
        TrackHeaderWidget* header = nullptr;
        auto it = keptTracks.find(track->itemID.getRawID());
        if (it != keptTracks.end()) {
            header = it->second;
            keptTracks.erase(it);
            header->refresh(&routing, anySoloed);
        } else {
            header = createTrackHeader(track, routing);
            header->refresh(nullptr, anySoloed);   // arm, mute and solo as saved
        }
        header->setSelected(track == selectedTrack_);
        header->setIndented(item.parentFolderId > 0);

        const bool hasRow = trackLayoutIdx < static_cast<int>(layout_.size());
        header->setCollapsed(hasRow && layout_[trackLayoutIdx].collapsed);
        header->setAutomationVisible(hasRow && layout_[trackLayoutIdx].automationVisible);
        header->setTakesVisible(hasRow && layout_[trackLayoutIdx].takesVisible);

        trackHeaders_.push_back(header);
        order.push_back(header);

        OrderedHeader oh;
        oh.isFolder = false;
        oh.track = track;
        oh.widget = header;
        orderedHeaders_.push_back(oh);

        if (hasRow && layout_[trackLayoutIdx].takesHeight() > 0.0) {
            auto* takesHeader = new TakeLanesHeader(editMgr_, track, headerContainer_);
            order.push_back(takesHeader);
            takeLaneHeaders_.push_back(takesHeader);
        }

        if (hasRow && layout_[trackLayoutIdx].automationVisible
            && !layout_[trackLayoutIdx].collapsed) {
            auto* laneHeader = new AutomationLaneHeader(track, editMgr_, headerContainer_);
            int idx = trackLayoutIdx;
            connect(laneHeader, &AutomationLaneHeader::parameterChanged,
                    this, [this, idx](te::AutomatableParameter* p) {
                        onAutomationParamChanged(idx, p);
                    });
            connect(laneHeader, &AutomationLaneHeader::closeRequested,
                    this, [this, track]() { toggleAutomation(track, false); });
            laneHeader->setLaneHeight(int(layout_[trackLayoutIdx].automationLaneHeight) - 1);
            laneHeader->selectParam(layout_[trackLayoutIdx].shownParam);

            order.push_back(laneHeader);
            automationLaneHeaders_.push_back(laneHeader);
        }

        trackLayoutIdx++;
    }

    // Anything kept but no longer listed (cannot normally happen).
    for (auto& [id, h] : keptTracks) retireTrackHeader(h);
    for (auto& [id, fh] : keptFolders) retireFolderHeader(fh);

    // Display order, touching the layout only when it changed.
    bool sameOrder = headerVLayout_->count() == static_cast<int>(order.size());
    for (int i = 0; sameOrder && i < static_cast<int>(order.size()); ++i)
        sameOrder = headerVLayout_->itemAt(i) && headerVLayout_->itemAt(i)->widget() == order[size_t(i)];
    if (!sameOrder) {
        for (auto* w : order)
            headerVLayout_->removeWidget(w);
        for (auto* w : order)
            headerVLayout_->addWidget(w);
    }

    bool sceneStale = false;

    int minNeeded = 0;
    for (int i = 0; i < static_cast<int>(trackHeaders_.size()); ++i) {
        if (i < static_cast<int>(layout_.size()) && layout_[i].collapsed) continue;
        minNeeded = std::max(minNeeded, trackHeaders_[i]->minimumSizeHint().height() + 1);
    }

    if (trackHeight_ < minNeeded) {
        trackHeight_ = minNeeded;
        rebuildLayout();
        sceneStale = true;
    }

    bool rowsGrew = false;
    std::vector<double> growth(layout_.size(), 0.0);
    for (int i = 0; i < static_cast<int>(trackHeaders_.size()); ++i) {
        double h = (i < static_cast<int>(layout_.size())) ? layout_[i].clipRowHeight : trackHeight_;
        trackHeaders_[i]->setTrackHeight(static_cast<int>(h) - 1);
        int actualH = trackHeaders_[i]->height() + 1;
        if (i < static_cast<int>(layout_.size()) && actualH > layout_[i].clipRowHeight) {
            growth[size_t(i)] = actualH - layout_[i].clipRowHeight;
            layout_[i].clipRowHeight = actualH;
            rowsGrew = true;
        }
    }
    if (rowsGrew) {
        // Shift the rows (and folder dividers) below each grown row; the
        // pattern lanes above the tracks stay where they are.
        double shift = 0.0;
        size_t f = 0;
        for (size_t i = 0; i < layout_.size(); ++i) {
            while (f < folderDividers_.size() && folderDividers_[f].yOffset <= layout_[i].yOffset + 1e-6)
                folderDividers_[f++].yOffset += shift;
            layout_[i].yOffset += shift;
            shift += growth[i];
        }
        for (; f < folderDividers_.size(); ++f) folderDividers_[f].yOffset += shift;
        sceneStale = true;
    }

    return sceneStale;
}

void TimelineView::syncHeaderScroll()
{
    // The headers must scroll as far as the timeline does: as tall as its
    // scene, plus the height of its horizontal scrollbar (they have none).
    const int extra = headerScrollArea_->viewport()->height() - graphicsView_->viewport()->height();
    const int needed = int(std::ceil(scene_->sceneRect().height())) + std::max(0, extra);
    if (headerContainer_->minimumHeight() != needed)
        headerContainer_->setMinimumHeight(needed);

    int vScrollVal = graphicsView_->verticalScrollBar()->value();
    headerScrollArea_->verticalScrollBar()->setValue(vScrollVal);
}

void TimelineView::toggleMarkerTempoLane()
{
    if (markerTempoRow_) {
        markerTempoRow_->setVisible(!markerTempoRow_->isVisible());
    }
}

void TimelineView::toggleVideoLane()
{
    if (videoRow_) {
        videoRow_->setVisible(!videoRow_->isVisible());
    }
}

bool TimelineView::isMarkerTempoLaneVisible() const
{
    return markerTempoRow_ && !markerTempoRow_->isHidden();
}

bool TimelineView::isVideoLaneVisible() const
{
    return videoRow_ && !videoRow_->isHidden();
}

void TimelineView::selectAllClips()
{
    for (auto* item : clipItems_)
        item->setSelected(true);
    for (auto* item : patternBlockItems_)
        item->setSelected(true);
}

void TimelineView::onTrackDragStarted(TrackHeaderWidget* header)
{
    reorderDragSourceIndex_ = -1;
    for (int i = 0; i < static_cast<int>(orderedHeaders_.size()); ++i) {
        if (orderedHeaders_[i].widget == header) {
            reorderDragSourceIndex_ = i;
            break;
        }
    }
    reorderCurrentIndex_ = reorderDragSourceIndex_;
    reorderGroupSize_ = 1;

    if (!reorderGhost_ && header->track()) {
        reorderGhost_ = new QLabel(nullptr);
        reorderGhost_->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint);
        reorderGhost_->setAttribute(Qt::WA_TransparentForMouseEvents);
        QString name = QString::fromStdString(header->track()->getName().toStdString());
        reorderGhost_->setText(name);
        reorderGhost_->setStyleSheet(
            "QLabel { background: rgba(0,168,150,200); color: #fff; "
            "font-size: 11px; font-weight: bold; padding: 4px 12px; "
            "border-radius: 4px; }");
        reorderGhost_->adjustSize();
        reorderGhost_->show();
    }
}

void TimelineView::onTrackDragMoved(TrackHeaderWidget* /*header*/, int globalY)
{
    if (reorderDragSourceIndex_ < 0) return;
    int n = static_cast<int>(orderedHeaders_.size());
    if (n <= 1) return;
    reorderLastGlobalY_ = globalY;

    if (reorderGhost_)
        reorderGhost_->move(QPoint(QCursor::pos().x() + 15, globalY - 10));

    QPoint containerPos = headerContainer_->mapFromGlobal(QPoint(0, globalY));

    // Highlight folder under cursor, clear others
    for (auto* fh : folderHeaders_) {
        bool over = containerPos.y() >= fh->geometry().top()
                 && containerPos.y() <= fh->geometry().bottom();
        fh->setDropHighlight(over);
    }

    // If cursor is over a folder header, don't reorder -- just hold
    // position and let the highlight indicate a drop target.
    for (int i = 0; i < n; ++i) {
        if (i == reorderCurrentIndex_) continue;
        if (!orderedHeaders_[i].isFolder) continue;
        auto* w = orderedHeaders_[i].widget;
        if (containerPos.y() >= w->geometry().top()
            && containerPos.y() <= w->geometry().bottom())
            return;
    }

    int targetIndex = n - 1;
    for (int i = 0; i < n; ++i) {
        auto* w = orderedHeaders_[i].widget;
        int mid = w->geometry().top() + w->height() / 2;
        if (containerPos.y() < mid) {
            targetIndex = i;
            break;
        }
    }
    targetIndex = std::clamp(targetIndex, 0, n - 1);

    if (targetIndex == reorderCurrentIndex_) return;

    auto moving = orderedHeaders_[reorderCurrentIndex_];
    orderedHeaders_.erase(orderedHeaders_.begin() + reorderCurrentIndex_);
    orderedHeaders_.insert(orderedHeaders_.begin() + targetIndex, moving);

    // Rebuild layout and reapply indent based on current positions
    for (auto& oh : orderedHeaders_)
        headerVLayout_->removeWidget(oh.widget);
    for (auto* h : automationLaneHeaders_)
        headerVLayout_->removeWidget(h);
    for (auto* h : takeLaneHeaders_)
        headerVLayout_->removeWidget(h);

    int currentFolder = 0;
    for (auto& oh : orderedHeaders_) {
        if (oh.isFolder) {
            currentFolder = oh.folderId;
        } else if (oh.track) {
            auto* th = qobject_cast<TrackHeaderWidget*>(oh.widget);
            if (th) {
                int fid = editMgr_->getTrackFolderId(oh.track);
                bool inFolder = (fid > 0) || (currentFolder > 0 && oh.widget == moving.widget);
                th->setIndented(inFolder);
            }
        }
        headerVLayout_->addWidget(oh.widget);
    }

    reorderCurrentIndex_ = targetIndex;
}

void TimelineView::onTrackDragFinished(TrackHeaderWidget* /*header*/)
{
    // Clear folder highlights
    for (auto* fh : folderHeaders_)
        fh->setDropHighlight(false);

    // Check if the drop landed on a folder header
    reorderDroppedOnFolder_ = false;
    reorderDropFolderId_ = 0;
    if (reorderLastGlobalY_ != 0 && reorderCurrentIndex_ >= 0) {
        QPoint containerPos = headerContainer_->mapFromGlobal(
            QPoint(0, reorderLastGlobalY_));
        for (int fi = 0; fi < static_cast<int>(orderedHeaders_.size()); ++fi) {
            if (!orderedHeaders_[fi].isFolder) continue;
            if (fi == reorderCurrentIndex_) continue;
            auto* w = orderedHeaders_[fi].widget;
            if (containerPos.y() >= w->geometry().top()
                && containerPos.y() <= w->geometry().bottom()) {
                reorderDroppedOnFolder_ = true;
                reorderDropFolderId_ = orderedHeaders_[fi].folderId;

                // Place dragged entry right after this folder header
                if (reorderCurrentIndex_ != fi + 1) {
                    auto moving = orderedHeaders_[reorderCurrentIndex_];
                    orderedHeaders_.erase(orderedHeaders_.begin() + reorderCurrentIndex_);
                    int insertAt = (reorderCurrentIndex_ < fi) ? fi : fi + 1;
                    insertAt = std::clamp(insertAt, 0,
                        static_cast<int>(orderedHeaders_.size()));
                    orderedHeaders_.insert(orderedHeaders_.begin() + insertAt, moving);
                    reorderCurrentIndex_ = insertAt;
                }
                break;
            }
        }
    }

    commitReorder();
}

void TimelineView::onFolderDragStarted(FolderHeaderWidget* header)
{
    reorderDragSourceIndex_ = -1;
    for (int i = 0; i < static_cast<int>(orderedHeaders_.size()); ++i) {
        if (orderedHeaders_[i].widget == header) {
            reorderDragSourceIndex_ = i;
            break;
        }
    }
    reorderCurrentIndex_ = reorderDragSourceIndex_;

    // Count the folder + its children as a group
    reorderGroupSize_ = 1;
    if (reorderDragSourceIndex_ >= 0) {
        int fid = orderedHeaders_[reorderDragSourceIndex_].folderId;
        for (int j = reorderDragSourceIndex_ + 1; j < static_cast<int>(orderedHeaders_.size()); ++j) {
            if (orderedHeaders_[j].isFolder) break;
            if (orderedHeaders_[j].track && editMgr_->getTrackFolderId(orderedHeaders_[j].track) == fid)
                reorderGroupSize_++;
            else
                break;
        }
    }

    if (!reorderGhost_) {
        reorderGhost_ = new QLabel(nullptr);
        reorderGhost_->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint);
        reorderGhost_->setAttribute(Qt::WA_TransparentForMouseEvents);
        QString name = editMgr_->getFolderName(header->folderId());
        reorderGhost_->setText(name);
        reorderGhost_->setStyleSheet(
            "QLabel { background: rgba(200,160,40,200); color: #fff; "
            "font-size: 11px; font-weight: bold; padding: 4px 12px; "
            "border-radius: 4px; }");
        reorderGhost_->adjustSize();
        reorderGhost_->show();
    }
}

void TimelineView::onFolderDragMoved(FolderHeaderWidget* /*header*/, int globalY)
{
    if (reorderDragSourceIndex_ < 0) return;
    int n = static_cast<int>(orderedHeaders_.size());
    if (n <= 1) return;
    reorderLastGlobalY_ = globalY;

    if (reorderGhost_)
        reorderGhost_->move(QPoint(QCursor::pos().x() + 15, globalY - 10));

    QPoint containerPos = headerContainer_->mapFromGlobal(QPoint(0, globalY));
    int targetIndex = n - reorderGroupSize_;
    for (int i = 0; i < n; ++i) {
        auto* w = orderedHeaders_[i].widget;
        int mid = w->geometry().top() + w->height() / 2;
        if (containerPos.y() < mid) {
            targetIndex = i;
            break;
        }
    }
    targetIndex = std::clamp(targetIndex, 0, n - reorderGroupSize_);

    if (targetIndex == reorderCurrentIndex_) return;

    // Move the folder group as a unit
    std::vector<OrderedHeader> group(
        orderedHeaders_.begin() + reorderCurrentIndex_,
        orderedHeaders_.begin() + reorderCurrentIndex_ + reorderGroupSize_);
    orderedHeaders_.erase(
        orderedHeaders_.begin() + reorderCurrentIndex_,
        orderedHeaders_.begin() + reorderCurrentIndex_ + reorderGroupSize_);
    if (targetIndex > reorderCurrentIndex_)
        targetIndex -= reorderGroupSize_;
    targetIndex = std::clamp(targetIndex, 0, static_cast<int>(orderedHeaders_.size()));
    orderedHeaders_.insert(orderedHeaders_.begin() + targetIndex,
                           group.begin(), group.end());

    for (auto& oh : orderedHeaders_)
        headerVLayout_->removeWidget(oh.widget);
    for (auto* h : automationLaneHeaders_)
        headerVLayout_->removeWidget(h);
    for (auto* h : takeLaneHeaders_)
        headerVLayout_->removeWidget(h);
    for (auto& oh : orderedHeaders_)
        headerVLayout_->addWidget(oh.widget);

    reorderCurrentIndex_ = targetIndex;
}

void TimelineView::onFolderDragFinished(FolderHeaderWidget* /*header*/)
{
    commitReorder();
}

void TimelineView::commitReorder()
{
    if (reorderGhost_) {
        delete reorderGhost_;
        reorderGhost_ = nullptr;
    }

    if (reorderDragSourceIndex_ < 0 || !editMgr_ || !editMgr_->edit()) {
        reorderDragSourceIndex_ = -1;
        reorderCurrentIndex_ = -1;
        reorderGroupSize_ = 1;
        reorderDroppedOnFolder_ = false;
        reorderDropFolderId_ = 0;
        reorderLastGlobalY_ = 0;
        return;
    }

    if (reorderCurrentIndex_ != reorderDragSourceIndex_
        || reorderDroppedOnFolder_) {
        // For single track drags: update ONLY the dragged track's folder.
        if (reorderGroupSize_ == 1) {
            auto& dragged = orderedHeaders_[reorderCurrentIndex_];
            if (!dragged.isFolder && dragged.track) {
                int newFolderId = 0;

                // If dropped on a folder header, join that folder
                if (reorderDroppedOnFolder_) {
                    newFolderId = reorderDropFolderId_;
                } else if (reorderCurrentIndex_ > 0) {
                    // Otherwise derive from previous entry
                    auto& prev = orderedHeaders_[reorderCurrentIndex_ - 1];
                    if (prev.isFolder)
                        newFolderId = prev.folderId;
                    else if (prev.track)
                        newFolderId = editMgr_->getTrackFolderId(prev.track);
                }
                editMgr_->moveTrackToFolder(dragged.track, newFolderId);
            }
        }
        // For folder drags (reorderGroupSize_ > 1): no membership changes.

        // Build display order from visible headers, re-inserting hidden
        // children of collapsed folders so they aren't lost.
        // Use a set to prevent any track appearing twice.
        QSet<uint64_t> addedTrackIds;

        auto allItems = editMgr_->getDisplayItems();
        QMap<int, QVector<EditManager::DisplayItem>> hiddenChildren;
        for (auto& fi : allItems) {
            if (fi.type == EditManager::DisplayItem::Track
                && fi.parentFolderId > 0
                && editMgr_->isFolderCollapsed(fi.parentFolderId)) {
                hiddenChildren[fi.parentFolderId].append(fi);
            }
        }

        QVector<EditManager::DisplayItem> newItems;
        for (auto& oh : orderedHeaders_) {
            EditManager::DisplayItem di;
            if (oh.isFolder) {
                di.type = EditManager::DisplayItem::Folder;
                di.folderId = oh.folderId;
                newItems.append(di);
                if (hiddenChildren.contains(oh.folderId)) {
                    for (auto& hidden : hiddenChildren[oh.folderId]) {
                        uint64_t tid = hidden.track->itemID.getRawID();
                        if (!addedTrackIds.contains(tid)) {
                            newItems.append(hidden);
                            addedTrackIds.insert(tid);
                        }
                    }
                }
            } else if (oh.track) {
                uint64_t tid = oh.track->itemID.getRawID();
                if (!addedTrackIds.contains(tid)) {
                    di.type = EditManager::DisplayItem::Track;
                    di.track = oh.track;
                    di.parentFolderId = editMgr_->getTrackFolderId(oh.track);
                    newItems.append(di);
                    addedTrackIds.insert(tid);
                }
            }
        }

        // Tracks the playlist hides (channel tracks holding only pattern
        // clips) have no header: they keep their place after the item that
        // preceded them, so the channel rack order does not change.
        {
            auto sameItem = [](const EditManager::DisplayItem& a, const EditManager::DisplayItem& b) {
                if (a.type != b.type) return false;
                return a.type == EditManager::DisplayItem::Folder ? a.folderId == b.folderId
                                                                  : a.track == b.track;
            };
            // The dragged track is no anchor: what followed it stays put.
            te::AudioTrack* dragged = (reorderGroupSize_ == 1 && reorderCurrentIndex_ >= 0
                                       && reorderCurrentIndex_ < static_cast<int>(orderedHeaders_.size()))
                                          ? orderedHeaders_[size_t(reorderCurrentIndex_)].track : nullptr;
            const EditManager::DisplayItem* previous = nullptr;
            for (auto& fi : allItems) {
                if (fi.type == EditManager::DisplayItem::Track && fi.track
                    && !addedTrackIds.contains(fi.track->itemID.getRawID())) {
                    int at = 0;
                    if (previous)
                        for (int k = 0; k < newItems.size(); ++k)
                            if (sameItem(newItems[k], *previous)) { at = k + 1; break; }
                    newItems.insert(at, fi);
                    addedTrackIds.insert(fi.track->itemID.getRawID());
                }
                if (!(fi.type == EditManager::DisplayItem::Track && dragged && fi.track == dragged))
                    previous = &fi;
            }
        }
        editMgr_->saveDisplayItems(newItems);
    }

    reorderDragSourceIndex_ = -1;
    reorderCurrentIndex_ = -1;
    reorderGroupSize_ = 1;
    reorderDroppedOnFolder_ = false;
    reorderDropFolderId_ = 0;
    reorderLastGlobalY_ = 0;

    onTracksChanged();
}

juce::Array<te::AudioTrack*> TimelineView::getVisibleTracks() const
{
    juce::Array<te::AudioTrack*> result;
    if (!editMgr_ || !editMgr_->edit()) return result;
    const auto items = shownDisplayItems();
    for (auto& item : items) {
        if (item.type != EditManager::DisplayItem::Track) continue;
        if (item.parentFolderId > 0 && editMgr_->isFolderCollapsed(item.parentFolderId))
            continue;
        result.add(item.track);
    }
    return result;
}

void TimelineView::rebuildLayout()
{
    if (!editMgr_ || !editMgr_->edit()) {
        layout_.clear();
        folderDividers_.clear();
        patternBlocks_.clear();
        patternLaneInfos_.clear();
        patternLaneCount_ = 0;
        if (patternLaneHeader_) patternLaneHeader_->setVisible(false);
        return;
    }

    // The pattern lanes come first; the tracks start below them.
    if (patternMgr_) {
        patternBlocks_ = playlist::patternBlocks(*patternMgr_);
        patternLaneCount_ = playlist::laneCount(patternBlocks_, patternMgr_->usedPlaylistLaneCount());
        patternLaneInfos_ = patternMgr_->playlistLanes(patternLaneCount_);
    } else {
        patternBlocks_.clear();
        patternLaneInfos_.clear();
        patternLaneCount_ = 0;
    }
    if (patternLaneHeader_) {
        if (patternLaneCount_ > 0)
            patternLaneHeader_->setLanes(patternLaneCount_, patternLaneHeight(), patternLaneInfos_);
        patternLaneHeader_->setVisible(patternLaneCount_ > 0);
    }

    auto displayItems = shownDisplayItems();

    // Save old layout state keyed by track ID (each row remembers its own
    // track: matching rows to today's visible tracks by index would hand a
    // deleted track's lane state to its neighbour). Rows of tracks hidden
    // for a while (channel tracks) come back with their state.
    std::map<uint64_t, TrackLayoutInfo> oldStateById;
    for (const auto& row : layout_)
        if (row.trackId.isValid())
            oldStateById[row.trackId.getRawID()] = row;
    for (const auto& [id, row] : stashedRows_)
        oldStateById.emplace(id, row);

    layout_.clear();
    folderDividers_.clear();

    double y = patternSectionHeight();
    int trackLayoutIdx = 0;

    for (auto& item : displayItems) {
        if (item.type == EditManager::DisplayItem::Folder) {
            FolderDividerInfo div;
            div.folderId = item.folderId;
            div.yOffset = y;
            folderDividers_.push_back(div);
            y += FolderDividerInfo::kHeight;
            continue;
        }

        if (item.parentFolderId > 0 && editMgr_->isFolderCollapsed(item.parentFolderId))
            continue;

        TrackLayoutInfo info;
        info.trackIndex = trackLayoutIdx;
        info.trackId = item.track->itemID;

        auto it = oldStateById.find(item.track->itemID.getRawID());
        if (it != oldStateById.end()) {
            info.automationVisible = it->second.automationVisible;
            info.automationLaneHeight = it->second.automationLaneHeight;
            info.shownParam = it->second.shownParam;
            info.collapsed = it->second.collapsed;
            info.clipRowHeight = it->second.clipRowHeight;
            info.takesVisible = it->second.takesVisible;
        } else {
            info.automationVisible = false;
            info.automationLaneHeight = kDefaultLaneHeight;
            info.shownParam = nullptr;
            info.collapsed = false;
            info.clipRowHeight = trackHeight_;
        }

        if (!info.collapsed)
            info.clipRowHeight = trackHeight_;

        if (info.automationVisible && !info.shownParam)
            info.shownParam = editMgr_->getVolumeParam(item.track);
        info.takeLaneCount = static_cast<int>(editMgr_->getTakes(item.track).size());

        info.yOffset = y;
        layout_.push_back(info);
        y += info.totalHeight();
        trackLayoutIdx++;
    }

    // Keep the state of rows not shown now, for tracks that still exist.
    // Their automation parameter is dropped (its plugin may go meanwhile).
    stashedRows_.clear();
    std::unordered_set<uint64_t> shownIds;
    for (const auto& row : layout_) shownIds.insert(row.trackId.getRawID());
    for (auto& [id, row] : oldStateById) {
        if (shownIds.count(id) || !editMgr_->findAudioTrack(te::EditItemID::fromRawID(id))) continue;
        TrackLayoutInfo kept = row;
        kept.shownParam = nullptr;
        stashedRows_.emplace(id, kept);
    }
}

double TimelineView::trackYOffset(int trackIndex) const
{
    if (trackIndex >= 0 && trackIndex < static_cast<int>(layout_.size()))
        return layout_[trackIndex].yOffset;
    return patternSectionHeight() + trackIndex * trackHeight_;
}

int TimelineView::trackIndexAtSceneY(double sceneY) const
{
    for (int i = 0; i < static_cast<int>(layout_.size()); ++i) {
        double top = layout_[i].yOffset;
        double bottom = top + layout_[i].totalHeight();
        if (sceneY >= top && sceneY < bottom)
            return i;
    }
    if (!layout_.empty() && sceneY >= layout_.back().yOffset + layout_.back().totalHeight())
        return static_cast<int>(layout_.size()) - 1;
    return 0;
}

void TimelineView::cleanupAutomationItems()
{
    for (auto* item : automationLaneItems_) {
        if (item->scene()) scene_->removeItem(item);
        delete item;
    }
    automationLaneItems_.clear();

    // Note: automationLaneHeaders_ are cleaned up by rebuildTrackHeaders(),
    // not here, to avoid double-delete.

    for (auto* handle : laneResizeHandles_) {
        if (handle->scene()) scene_->removeItem(handle);
        delete handle;
    }
    laneResizeHandles_.clear();
}

void TimelineView::rebuildAutomationLanes(double sceneWidth)
{
    cleanupAutomationItems();
    if (!editMgr_ || !editMgr_->edit()) return;

    auto tracks = getVisibleTracks();
    auto& theme = ThemeManager::instance().current();

    for (int i = 0; i < static_cast<int>(layout_.size()); ++i) {
        if (!layout_[i].automationVisible || layout_[i].collapsed || i >= tracks.size()) continue;

        auto* track = tracks[i];
        auto* param = layout_[i].shownParam;
        // The chosen parameter dies with its plugin (effect removed, instrument
        // replaced); fall back to volume rather than painting a freed curve.
        if (param && !editMgr_->getAutomatableParamsForTrack(track).contains(param)) {
            param = nullptr;
            layout_[i].shownParam = nullptr;
        }
        if (!param) param = editMgr_->getVolumeParam(track);
        if (!param) continue;

        double laneY = layout_[i].automationLaneY();
        double laneH = layout_[i].automationLaneHeight;

        auto* laneItem = new AutomationLaneItem(param, editMgr_->edit(),
                                                 pixelsPerBeat_, laneH,
                                                 &snapper_);
        laneItem->setPos(0, laneY);
        laneItem->setSceneWidth(sceneWidth);
        laneItem->setZValue(2);
        scene_->addItem(laneItem);
        automationLaneItems_.push_back(laneItem);

        // Resize handle at bottom of lane
        auto* handle = scene_->addRect(0, laneY + laneH - kResizeHandleHeight,
                                        sceneWidth, kResizeHandleHeight,
                                        QPen(Qt::NoPen),
                                        QBrush(theme.border.lighter(130)));
        handle->setZValue(3);
        handle->setCursor(Qt::SizeVerCursor);
        handle->setData(0, i);
        laneResizeHandles_.push_back(handle);
    }
}

void TimelineView::toggleAutomation(te::AudioTrack* track, bool visible)
{
    if (!editMgr_) return;
    auto visTracks = getVisibleTracks();
    for (int i = 0; i < visTracks.size(); ++i) {
        if (visTracks[i] == track && i < static_cast<int>(layout_.size())) {
            layout_[i].automationVisible = visible;
            if (visible && !layout_[i].shownParam)
                layout_[i].shownParam = editMgr_->getVolumeParam(track);

            QTimer::singleShot(0, this, [this]() {
                rebuildLayout();
                rebuildClips();
                rebuildTrackHeaders();
            });
            return;
        }
    }
}

void TimelineView::toggleTakes(te::AudioTrack* track, bool visible)
{
    auto visTracks = getVisibleTracks();
    for (int i = 0; i < visTracks.size(); ++i) {
        if (visTracks[i] == track && i < static_cast<int>(layout_.size())) {
            layout_[i].takesVisible = visible;
            // Deferred: the rebuild deletes the header whose button sent this.
            QTimer::singleShot(0, this, [this]() {
                rebuildLayout();
                rebuildClips();
                rebuildTrackHeaders();
            });
            return;
        }
    }
}

void TimelineView::cleanupTakeLaneItems()
{
    for (auto* item : takeLaneItems_) {
        if (item->scene()) scene_->removeItem(item);
        delete item;
    }
    takeLaneItems_.clear();
}

void TimelineView::rebuildTakeLanes(double sceneWidth)
{
    cleanupTakeLaneItems();
    if (!editMgr_ || !editMgr_->edit()) return;

    auto tracks = getVisibleTracks();
    for (int i = 0; i < static_cast<int>(layout_.size()) && i < tracks.size(); ++i) {
        if (layout_[i].takesHeight() <= 0.0) continue;
        const auto takes = editMgr_->getTakes(tracks[i]);
        for (int t = 0; t < static_cast<int>(takes.size()); ++t) {
            auto* lane = new TakeLaneItem(editMgr_, tracks[i], takes[size_t(t)],
                                          pixelsPerBeat_, &snapper_);
            lane->setSceneWidth(sceneWidth);
            lane->setPos(0, layout_[i].yOffset + layout_[i].clipRowHeight
                                + t * TakeLaneItem::kLaneHeight);
            lane->setZValue(2);
            scene_->addItem(lane);
            takeLaneItems_.push_back(lane);
        }
    }
}

void TimelineView::toggleCollapse(te::AudioTrack* track, bool collapsed)
{
    if (!editMgr_) return;
    auto visTracks = getVisibleTracks();
    for (int i = 0; i < visTracks.size(); ++i) {
        if (visTracks[i] == track && i < static_cast<int>(layout_.size())) {
            layout_[i].collapsed = collapsed;
            layout_[i].clipRowHeight = collapsed ? kCollapsedTrackHeight : trackHeight_;

            QTimer::singleShot(0, this, [this]() {
                rebuildLayout();
                rebuildClips();
                rebuildTrackHeaders();
            });
            return;
        }
    }
}

void TimelineView::onAutomationParamChanged(int trackIndex, te::AutomatableParameter* param)
{
    if (trackIndex < 0 || trackIndex >= static_cast<int>(layout_.size())) return;
    layout_[trackIndex].shownParam = param;
    QTimer::singleShot(0, this, [this]() {
        rebuildClips();
        rebuildTrackHeaders();
    });
}

void TimelineView::rebuildClips()
{
    qDebug() << "[rebuildClips] start";
    // A channel track started or stopped being hidden (a clip dragged off or
    // onto it, a copy dropped...) without a tracks/edit signal yet: the rows
    // would no longer match the headers, so take the full path.
    if (patternMgr_ && !insideTracksChanged_ && editMgr_ && editMgr_->edit()
        && !trackHeadersMatchVisibleTracks()) {
        onTracksChanged();
        return;
    }
    auto& theme = ThemeManager::instance().current();

    // Keep the clip selection across the rebuild (nudging rebuilds each step).
    std::vector<te::EditItemID> selectedClipIds;
    for (auto* item : clipItems_)
        if (item->isSelected() && item->clip() && editMgr_ && editMgr_->isClipValid(item->clip()))
            selectedClipIds.push_back(item->clip()->itemID);
    std::vector<int> selectedPlacementIds;
    for (auto* item : patternBlockItems_)
        if (item->isSelected()) selectedPlacementIds.push_back(item->placementId());
    if (!pendingSelectedPlacements_.empty()) {
        selectedPlacementIds = std::move(pendingSelectedPlacements_);
        pendingSelectedPlacements_.clear();
    }

    for (auto* item : patternBlockItems_) scene_->removeItem(item);
    qDeleteAll(patternBlockItems_);
    patternBlockItems_.clear();

    for (auto* item : clipItems_) scene_->removeItem(item);
    for (auto* item : trackBgItems_) scene_->removeItem(item);
    for (auto* item : gridLineItems_) scene_->removeItem(item);
    for (auto* item : trackSeparatorItems_) scene_->removeItem(item);
    clearMidiClipDrawPreview();
    cleanupAutomationItems();
    cleanupTakeLaneItems();

    qDeleteAll(clipItems_);
    qDeleteAll(trackBgItems_);
    qDeleteAll(gridLineItems_);
    qDeleteAll(trackSeparatorItems_);
    clipItems_.clear();
    trackBgItems_.clear();
    gridLineItems_.clear();
    trackSeparatorItems_.clear();

    if (!editMgr_ || !editMgr_->edit()) return;

    rebuildLayout();

    auto tracks = getVisibleTracks();
    int numTracks = tracks.size();
    qDebug() << "[rebuildClips] numTracks:" << numTracks;

    double beatsPerBar = editMgr_ ? editMgr_->getTimeSigNumerator() : 4;
    double totalBeats = beatsPerBar * 200.0;
    for (auto* track : tracks) {
        for (auto* clip : track->getClips()) {
            auto& ts = clip->edit.tempoSequence;
            auto endTime = clip->getPosition().getEnd();
            const double endBeat = ts.toBeats(endTime).inBeats();
            totalBeats = std::max(totalBeats, endBeat + beatsPerBar * 8.0);
        }
    }
    for (const auto& b : patternBlocks_)
        totalBeats = std::max(totalBeats, b.startBeat + b.lengthBeats + beatsPerBar * 8.0);
    double sceneWidth = totalBeats * pixelsPerBeat_;
    double sceneHeight = 0.0;
    if (!layout_.empty())
        sceneHeight = layout_.back().yOffset + layout_.back().totalHeight();
    if (!folderDividers_.empty()) {
        double folderBottom = folderDividers_.back().yOffset + FolderDividerInfo::kHeight;
        sceneHeight = std::max(sceneHeight, folderBottom);
    }
    sceneHeight = std::max(sceneHeight, patternSectionHeight());
    if (sceneHeight <= 0.0)
        sceneHeight = numTracks * trackHeight_;
    scene_->setSceneRect(0, 0, sceneWidth, std::max(sceneHeight, double(height())));

    playheadLine_->setLine(0, 0, 0, sceneHeight);

    // Draw folder divider backgrounds and collapsed clip previews
    QColor folderBg = theme.surface.lighter(112);
    QPen folderBorder(QColor(255, 185, 50, 80), 1.0);
    for (auto& div : folderDividers_) {
        auto* bgItem = scene_->addRect(0, div.yOffset, sceneWidth,
                                        FolderDividerInfo::kHeight,
                                        folderBorder, QBrush(folderBg));
        bgItem->setZValue(-1.5);
        trackBgItems_.push_back(bgItem);

        if (!editMgr_->isFolderCollapsed(div.folderId)) continue;

        // Gather child tracks and draw mini clip rectangles
        auto allTracks = editMgr_->getAudioTracks();
        int childCount = 0;
        for (auto* t : allTracks)
            if (editMgr_->getTrackFolderId(t) == div.folderId)
                childCount++;
        if (childCount == 0) continue;

        double laneH = FolderDividerInfo::kHeight - 4.0;
        double perTrackH = std::max(2.0, std::min(laneH / childCount, 6.0));
        int childIdx = 0;

        for (auto* t : allTracks) {
            if (editMgr_->getTrackFolderId(t) != div.folderId) continue;
            bool isMidi = editMgr_->isMidiTrack(t);
            QColor clipColor = isMidi ? theme.midiClipBody.lighter(120)
                                      : theme.clipBody.lighter(120);
            clipColor.setAlpha(180);
            double clipY = div.yOffset + 2.0 + childIdx * perTrackH;

            auto& ts = editMgr_->edit()->tempoSequence;
            for (auto* clip : t->getClips()) {
                double startBeat = ts.toBeats(clip->getPosition().getStart()).inBeats();
                double endBeat = ts.toBeats(clip->getPosition().getEnd()).inBeats();
                double cx = startBeat * pixelsPerBeat_;
                double cw = std::max(2.0, (endBeat - startBeat) * pixelsPerBeat_);

                auto* miniClip = scene_->addRect(
                    cx, clipY, cw, std::max(1.5, perTrackH - 0.5),
                    QPen(Qt::NoPen), QBrush(clipColor));
                miniClip->setZValue(-1.0);
                trackBgItems_.push_back(miniClip);
            }
            childIdx++;
        }
    }

    // Pattern lanes: alternating stripes, a line between lanes and a
    // stronger one under the section.
    if (patternLaneCount_ > 0) {
        const double laneH = patternLaneHeight();
        QPen laneSeparator(theme.border, 1.0);
        for (int l = 0; l < patternLaneCount_; ++l) {
            QColor bg = (l % 2 == 0) ? theme.trackBackground.darker(108) : theme.trackBackground.darker(102);
            // A lane with its own colour is tinted with it, slightly.
            if (l < patternLaneInfos_.size() && patternLaneInfos_[l].colour.isValid()) {
                const QColor c = patternLaneInfos_[l].colour;
                const double t = 0.08;
                bg = QColor(int(bg.red() * (1.0 - t) + c.red() * t), int(bg.green() * (1.0 - t) + c.green() * t),
                            int(bg.blue() * (1.0 - t) + c.blue() * t));
            }
            auto* laneBg = scene_->addRect(0, l * laneH, sceneWidth, laneH, QPen(Qt::NoPen), QBrush(bg));
            laneBg->setZValue(-2);
            trackBgItems_.push_back(laneBg);
            if (l + 1 < patternLaneCount_) {
                auto* line = scene_->addLine(0, (l + 1) * laneH, sceneWidth, (l + 1) * laneH, laneSeparator);
                line->setZValue(-0.5);
                trackSeparatorItems_.push_back(line);
            }
        }
        auto* bottom = scene_->addLine(0, patternSectionHeight() - 1.0, sceneWidth, patternSectionHeight() - 1.0,
                                       QPen(theme.separator, 2.0));
        bottom->setZValue(-0.4);
        trackSeparatorItems_.push_back(bottom);
    }

    for (int i = 0; i < numTracks; ++i) {
        double y = trackYOffset(i);
        double thisH = (i < static_cast<int>(layout_.size())) ? layout_[i].clipRowHeight : trackHeight_;
        QColor bg = (i % 2 == 0) ? theme.trackBackground
                                  : theme.trackBackground.lighter(108);
        auto* bgItem = scene_->addRect(0, y, sceneWidth, thisH,
                                        QPen(Qt::NoPen), QBrush(bg));
        bgItem->setZValue(-2);
        trackBgItems_.push_back(bgItem);

        if (i < static_cast<int>(layout_.size()) && layout_[i].automationVisible && !layout_[i].collapsed) {
            double laneY = layout_[i].automationLaneY();
            double laneH = layout_[i].automationLaneHeight;
            QColor laneBg = theme.surface.darker(110);
            auto* laneBgItem = scene_->addRect(0, laneY, sceneWidth, laneH,
                                                QPen(Qt::NoPen), QBrush(laneBg));
            laneBgItem->setZValue(-2);
            trackBgItems_.push_back(laneBgItem);
        }
    }

    QPen separatorPen(theme.border.lighter(120), 1.0);
    for (int i = 0; i <= numTracks; ++i) {
        double y;
        if (i < numTracks)
            y = trackYOffset(i);
        else if (!layout_.empty())
            y = layout_.back().yOffset + layout_.back().totalHeight();
        else
            y = numTracks * trackHeight_;
        auto* line = scene_->addLine(0, y, sceneWidth, y, separatorPen);
        line->setZValue(-0.5);
        trackSeparatorItems_.push_back(line);
    }

    drawGridLines();
    qDebug() << "[rebuildClips] grid done, building clip items";

    // With the channel tracks hidden, pattern clips are only ever drawn as
    // their placement's block, also on a channel track shown because it
    // holds other clips too.
    const bool blocksOnly = patternMgr_ && !showChannelTracks_;
    for (int ti = 0; ti < numTracks; ++ti) {
        auto* track = tracks[ti];
        double clipH = (ti < static_cast<int>(layout_.size())) ? layout_[ti].clipRowHeight : trackHeight_;
        int clipIdx = 0;
        for (auto* clip : track->getClips()) {
            if (blocksOnly && patternMgr_->patternOfClip(clip) > 0)
                continue;
            if (auto* mc = dynamic_cast<te::MidiClip*>(clip)) {
                if (editMgr_->isLinkedSecondary(mc))
                    continue;
            }

            qDebug() << "[rebuildClips] track" << ti << "clip" << clipIdx
                     << QString::fromStdString(clip->getName().toStdString());
            EditManager::ensureAutoCrossfade(clip);
            auto* item = new ClipItem(clip, ti, pixelsPerBeat_, clipH);
            item->setDragContext(&snapper_, editMgr_,
                                &pixelsPerBeat_, &trackHeight_, numTracks,
                                [this]() { rebuildClips(); });
            item->setTrackYOffsetFunc([this](int idx) { return trackYOffset(idx); });
            item->setTrackAtYFunc([this](double y) { return trackIndexAtSceneY(y); });
            // Row indices count only the tracks shown (hidden channel tracks
            // and collapsed folders' tracks are left out).
            item->setTrackForIndexFunc([this](int idx) -> te::AudioTrack* {
                const auto shown = getVisibleTracks();
                return idx >= 0 && idx < shown.size() ? shown[idx] : nullptr;
            });
            if (item->isMidiClip()) {
                if (auto* mc = dynamic_cast<te::MidiClip*>(clip)) {
                    auto linked = editMgr_->getLinkedMidiClips(track, mc);
                    item->setLinkedChannelCount(static_cast<int>(linked.size()));
                    item->loadMidiPreviewFromClips(linked);
                } else {
                    item->loadMidiPreview();
                }
            } else {
                // Points cover the whole file, of which the clip may show only part.
                double sourceRatio = 1.0;
                if (auto* acb = dynamic_cast<te::AudioClipBase*>(clip)) {
                    const double clipSecs = clip->getPosition().getLength().inSeconds();
                    const double srcSecs = acb->getSourceLength().inSeconds();
                    if (clipSecs > 0.0 && srcSecs > clipSecs && !clip->isLooping())
                        sourceRatio = srcSecs / clipSecs;
                }
                const int waveformPoints = std::clamp(
                    static_cast<int>(std::max(50.0, item->rect().width() * sourceRatio / 2.0)),
                    50, 8192);
                item->loadWaveform(waveformPoints);
            }
            item->updateGeometry(pixelsPerBeat_, clipH, 0);
            double yOff = trackYOffset(ti);
            item->setPos(item->pos().x(), yOff);
            item->setRect(0, 0, item->rect().width(), clipH - 2);
            item->setZValue(1);
            scene_->addItem(item);
            if (std::find(selectedClipIds.begin(), selectedClipIds.end(), clip->itemID)
                != selectedClipIds.end())
                item->setSelected(true);
            clipItems_.push_back(item);
            ++clipIdx;
        }
    }

    buildPatternBlocks(sceneWidth, selectedPlacementIds);
    rebuildAutomationLanes(sceneWidth);
    rebuildTakeLanes(sceneWidth);
    updateLoopOverlay();
    updateSelectionOverlay();
    qDebug() << "[rebuildClips] done";
}

void TimelineView::drawGridLines()
{
    auto& theme = ThemeManager::instance().current();
    double sceneW = scene_->sceneRect().width();
    double sceneH = scene_->sceneRect().height();

    double beatsPerBar = editMgr_ ? editMgr_->getTimeSigNumerator() : 4;
    double totalBeats = sceneW / pixelsPerBeat_;

    for (double beat = 0; beat < totalBeats; beat += 1.0) {
        double x = beat * pixelsPerBeat_;
        bool isMajor = (std::fmod(beat, beatsPerBar) < 0.01);
        QPen pen(isMajor ? theme.gridLineMajor : theme.gridLine,
                 isMajor ? 1.0 : 0.5);
        auto* line = scene_->addLine(x, 0, x, sceneH, pen);
        line->setZValue(-1);
        gridLineItems_.push_back(line);
    }
}

// ── Lane resize handling ─────────────────────────────────────────────────────


void TimelineView::updatePlayhead()
{
    if (!editMgr_ || !editMgr_->edit()) return;

    auto& ts = editMgr_->edit()->tempoSequence;
    auto pos = editMgr_->transport().getPosition();
    double beat = ts.toBeats(pos).inBeats();

    double x = beat * pixelsPerBeat_;
    playheadLine_->setLine(x, 0, x, scene_->sceneRect().height());
    ruler_->setPlayheadBeat(beat);

    bool isPlaying = editMgr_->transport().isPlaying();

    for (auto* lane : automationLaneItems_)
        lane->setPlayheadBeat(beat);

    // When transport stops, refresh automation lanes to show any
    // newly recorded automation data from the engine's punchOut
    if (wasPlaying_ && !isPlaying) {
        for (auto* lane : automationLaneItems_)
            lane->rebuildFromCurve();
    }
    wasPlaying_ = isPlaying;

    updateRecordingPreviews();

    if (markerTempoLane_ && markerTempoLane_->isVisible()) {
        double playBeat = ts.toBeats(editMgr_->transport().getPosition()).inBeats();
        markerTempoLane_->setPlayheadBeat(playBeat);
    }

    if (videoLane_ && videoLane_->isVisible()) {
        double playBeat = ts.toBeats(editMgr_->transport().getPosition()).inBeats();
        videoLane_->setPlayheadBeat(playBeat);
    }

    if (isPlaying) {
        graphicsView_->ensureVisible(x, graphicsView_->mapToScene(
            graphicsView_->viewport()->rect().center()).y(),
            50, 10, 50, 0);
    }
}

void TimelineView::updateRecordingPreviews()
{
    auto* edit = editMgr_ ? editMgr_->edit() : nullptr;
    const bool recording = edit && edit->getTransport().isRecording();
    std::set<te::EditItemID> live;

    if (recording) {
        auto tracks = getVisibleTracks();
        for (int i = 0; i < tracks.size(); ++i) {
            auto* track = tracks[i];
            const double rowH = i < int(layout_.size()) ? layout_[i].clipRowHeight : trackHeight_;
            auto it = recordingPreviews_.find(track->itemID);
            RecordingPreviewItem* item = it != recordingPreviews_.end() ? it->second : nullptr;
            if (!item) {
                // Only make an item once the track is actually recording.
                bool trackRecording = false;
                for (auto* idi : edit->getEditInputDevices().getDevicesForTargetTrack(*track))
                    if (idi->isRecording(track->itemID)) { trackRecording = true; break; }
                if (!trackRecording) continue;
                item = new RecordingPreviewItem(*edit, track->itemID);
                scene_->addItem(item);
                recordingPreviews_[track->itemID] = item;
            }
            if (item->refresh(pixelsPerBeat_, trackYOffset(i), rowH, editMgr_->getTrackColour(track)))
                live.insert(track->itemID);
        }
    }

    for (auto it = recordingPreviews_.begin(); it != recordingPreviews_.end();) {
        if (live.count(it->first)) { ++it; continue; }
        scene_->removeItem(it->second);
        delete it->second;
        it = recordingPreviews_.erase(it);
    }
    // The looper's pads, printing as they play.
    std::set<te::EditItemID> printing;
    // (Runs every playhead tick: the visible tracks only when something prints.)
    const auto prints = edit ? editMgr_->looper().livePrints() : std::vector<LooperEngine::LivePrint>{};
    if (!prints.empty()) {
        auto tracks = getVisibleTracks();
        for (const auto& print : prints) {
            int i = 0;
            while (i < tracks.size() && tracks[i]->itemID != print.track) ++i;
            if (i >= tracks.size()) continue;
            auto*& item = looperPreviews_[print.track];
            if (!item) {
                item = new LooperPrintPreviewItem(*edit);
                scene_->addItem(item);
            }
            const double rowH = i < int(layout_.size()) ? layout_[i].clipRowHeight : trackHeight_;
            item->refresh(print, pixelsPerBeat_, trackYOffset(i), rowH,
                          editMgr_->getTrackColour(tracks[i]));
            printing.insert(print.track);
        }
    }
    for (auto it = looperPreviews_.begin(); it != looperPreviews_.end();) {
        if (printing.count(it->first)) { ++it; continue; }
        scene_->removeItem(it->second);
        delete it->second;
        it = looperPreviews_.erase(it);
    }
}

// ── Loop region helpers ──────────────────────────────────────────────────────

void TimelineView::updateLoopOverlay()
{
    if (!loopOverlayItem_) return;

    bool visible = ruler_->regionVisible();
    loopOverlayItem_->setVisible(visible);
    if (visible) {
        const bool punch = editMgr_ && editMgr_->isPunchEnabled();
        auto& theme = ThemeManager::instance().current();
        QColor regionColor = punch ? theme.transportRecord : theme.accent;
        regionColor.setAlpha(punch ? 16 : 10);
        loopOverlayItem_->setBrush(regionColor);
        double x1 = ruler_->loopInBeat() * pixelsPerBeat_;
        double x2 = ruler_->loopOutBeat() * pixelsPerBeat_;
        double h = scene_->sceneRect().height();
        if (h < 1.0) h = 2000.0;
        loopOverlayItem_->setRect(x1, 0, x2 - x1, h);
    }
}

void TimelineView::setLoopInAtPlayhead()
{
    if (!editMgr_ || !editMgr_->edit()) return;
    auto& ts = editMgr_->edit()->tempoSequence;
    double beat = ts.toBeats(editMgr_->transport().getPosition()).inBeats();
    beat = snapper_.snapBeat(std::max(0.0, beat));

    double outBeat = ruler_->loopOutBeat();
    if (outBeat <= beat)
        outBeat = beat + editMgr_->getTimeSigNumerator();

    ruler_->setLoopRegion(beat, outBeat);
    ruler_->setLoopEnabled(true);
    applyLoopRegionToTransport(beat, outBeat);
    updateLoopOverlay();
}

void TimelineView::setLoopOutAtPlayhead()
{
    if (!editMgr_ || !editMgr_->edit()) return;
    auto& ts = editMgr_->edit()->tempoSequence;
    double beat = ts.toBeats(editMgr_->transport().getPosition()).inBeats();
    beat = snapper_.snapBeat(std::max(0.0, beat));

    double inBeat = ruler_->loopInBeat();
    if (inBeat >= beat)
        inBeat = std::max(0.0, beat - editMgr_->getTimeSigNumerator());

    ruler_->setLoopRegion(inBeat, beat);
    ruler_->setLoopEnabled(true);
    applyLoopRegionToTransport(inBeat, beat);
    updateLoopOverlay();
}

void TimelineView::applyLoopRegionToTransport(double inBeat, double outBeat)
{
    if (!editMgr_ || !editMgr_->edit()) return;
    auto& ts = editMgr_->edit()->tempoSequence;
    auto& transport = editMgr_->transport();

    auto inTime = ts.toTime(tracktion::BeatPosition::fromBeats(inBeat));
    auto outTime = ts.toTime(tracktion::BeatPosition::fromBeats(outBeat));

    transport.loopPoint1 = inTime;
    transport.loopPoint2 = outTime;

    updateLoopOverlay();
}

void TimelineView::onLoopToggled(bool enabled)
{
    Q_UNUSED(enabled);
    syncLoopStateFromTransport();
}

void TimelineView::syncLoopStateFromTransport()
{
    if (!editMgr_ || !editMgr_->edit()) return;
    auto& ts = editMgr_->edit()->tempoSequence;
    auto& transport = editMgr_->transport();

    bool looping = transport.looping.get();
    double inBeat = ts.toBeats(transport.loopPoint1.get()).inBeats();
    double outBeat = ts.toBeats(transport.loopPoint2.get()).inBeats();

    ruler_->setLoopRegion(std::max(0.0, inBeat), std::max(0.0, outBeat));
    ruler_->setLoopEnabled(looping);
    ruler_->setPunchEnabled(editMgr_->isPunchEnabled());
    updateLoopOverlay();
}

void TimelineView::handleFileDrop(const QString& path, double xPos, int yPos)
{
    if (!editMgr_ || !editMgr_->edit()) return;

    juce::File droppedFile(path.toStdString());
    if (!droppedFile.existsAsFile()) return;

    double beat = xPos / pixelsPerBeat_;
    int trackIdx = trackIndexAtSceneY(double(yPos));

    beat = snapper_.snapBeat(beat);
    if (beat < 0) beat = 0;

    auto tracks = getVisibleTracks();
    if (trackIdx < 0) trackIdx = 0;
    if (trackIdx >= tracks.size()) trackIdx = tracks.size() - 1;

    auto ext = droppedFile.getFileExtension().toLowerCase();
    bool isMidiFile = (ext == ".mid" || ext == ".midi");

    // Dropped on the pattern lanes, or with every track hidden (a beat made
    // of channels only): onto a new track of its own (audio files onto the
    // first audio track shown, as for a drop on a MIDI track).
    if (tracks.isEmpty() || inPatternSection(double(yPos))) {
        if (isMidiFile) {
            auto* newTrack = editMgr_->addMidiTrack();
            if (!newTrack) return;
            editMgr_->importMidiFileToTrack(*newTrack, droppedFile, beat);
        } else {
            te::AudioTrack* dest = nullptr;
            for (auto* t : tracks)
                if (!editMgr_->isMidiTrack(t) && !editMgr_->isBusTrack(t)) { dest = t; break; }
            if (!dest) dest = editMgr_->addAudioTrack();
            if (!dest) return;
            editMgr_->addAudioClipToTrack(*dest, droppedFile, beat);
        }
        rebuildClips();
        return;
    }
    bool destIsMidiTrack = editMgr_->isMidiTrack(tracks[trackIdx]);

    if (isMidiFile) {
        editMgr_->importMidiFileToTrack(*tracks[trackIdx], droppedFile, beat);
    } else {
        if (destIsMidiTrack) {
            int altIdx = -1;
            for (int i = 0; i < tracks.size(); ++i) {
                if (!editMgr_->isMidiTrack(tracks[i])) { altIdx = i; break; }
            }
            if (altIdx < 0) {
                auto* newTrack = editMgr_->addAudioTrack();
                if (!newTrack) return;
                editMgr_->addAudioClipToTrack(*newTrack, droppedFile, beat);
            } else {
                editMgr_->addAudioClipToTrack(*tracks[altIdx], droppedFile, beat);
            }
        } else {
            editMgr_->addAudioClipToTrack(*tracks[trackIdx], droppedFile, beat);
        }
    }
    rebuildClips();
}

void TimelineView::splitSelectedClipsAtPlayhead()
{
    if (!editMgr_ || !editMgr_->edit())
        return;

    // With a time selection, split every selected track at both its edges.
    if (selection_.active) {
        const auto range = selectionTimeRange();
        const auto tracks = selectionTracks();
        editMgr_->splitTracksAt(tracks, range.getStart());
        editMgr_->splitTracksAt(tracks, range.getEnd());
        return;
    }

    const auto playheadTime = editMgr_->transport().getPosition();
    bool didSplitAny = false;

    std::vector<te::MidiClip*> linkedToSplit;

    for (auto* item : clipItems_) {
        if (!item || !item->isSelected())
            continue;

        auto* clip = item->clip();
        if (!clip)
            continue;

        const auto clipRange = clip->getPosition().time;
        if (playheadTime <= clipRange.getStart() || playheadTime >= clipRange.getEnd())
            continue;

        if (auto* mc = dynamic_cast<te::MidiClip*>(clip)) {
            auto* track = mc->getAudioTrack();
            if (track) {
                auto linked = editMgr_->getLinkedMidiClips(track, mc);
                for (auto* lc : linked) {
                    if (lc != mc)
                        linkedToSplit.push_back(lc);
                }
            }
        }

        if (auto* clipTrack = dynamic_cast<te::ClipTrack*>(clip->getClipTrack())) {
            if (clipTrack->splitClip(*clip, playheadTime) != nullptr)
                didSplitAny = true;
        }
    }

    for (auto* lc : linkedToSplit) {
        if (auto* clipTrack = dynamic_cast<te::ClipTrack*>(lc->getClipTrack())) {
            clipTrack->splitClip(*lc, playheadTime);
        }
    }

    if (didSplitAny)
        rebuildClips();
}

void TimelineView::deleteSelectedClips()
{
    if (!editMgr_ || !editMgr_->edit()) return;

    std::vector<te::Clip*> toDelete;
    for (auto* item : clipItems_) {
        if (item && item->isSelected() && item->clip())
            toDelete.push_back(item->clip());
    }

    // Clips only (cut uses it after copying them); Delete removes the
    // selected pattern blocks too (deleteSelection).
    if (toDelete.empty()) return;

    const bool ripple = rippleEditing()
                     || (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
    editMgr_->deleteClips(withLinkedClips(toDelete), ripple);
    emit selectedClipsDeleted();
}

std::vector<te::Clip*> TimelineView::withLinkedClips(const std::vector<te::Clip*>& clips) const
{
    std::vector<te::Clip*> result = clips;
    for (auto* clip : clips) {
        auto* mc = dynamic_cast<te::MidiClip*>(clip);
        auto* track = mc ? mc->getAudioTrack() : nullptr;
        if (!track) continue;
        for (auto* lc : editMgr_->getLinkedMidiClips(track, mc))
            if (std::find(result.begin(), result.end(), lc) == result.end())
                result.push_back(lc);
    }
    return result;
}

ClipItem* TimelineView::clipItemAt(QPointF scenePos) const
{
    for (auto* item : scene_->items(scenePos))
        if (auto* ci = dynamic_cast<ClipItem*>(item))
            return ci;
    return nullptr;
}

// ── Edit tools and the time selection ───────────────────────────────────────

void TimelineView::setEditTool(EditTool tool)
{
    if (tool == activeEditTool()) return;
    setActiveEditTool(tool);
    clearMidiClipDrawPreview();
    graphicsView_->viewport()->setCursor(cursorForTool(tool));
    emit editToolChanged(tool);
}

void TimelineView::handleToolClick(QPointF scenePos, Qt::KeyboardModifiers mods)
{
    if (!editMgr_ || !editMgr_->edit()) return;
    auto& ts = editMgr_->edit()->tempoSequence;
    const double beat = snapper_.snapBeat(std::max(0.0, scenePos.x() / pixelsPerBeat_));
    const auto time = ts.toTime(tracktion::BeatPosition::fromBeats(beat));

    switch (activeEditTool()) {
        case EditTool::Range:
            // A click without a drag places the playhead.
            clearTimeSelection();
            editMgr_->seek(time);
            break;
        case EditTool::Razor:
            // Shift+click cuts every track at that point.
            if (mods & Qt::ShiftModifier) {
                editMgr_->splitTracksAt(getVisibleTracks(), time);
            } else if (auto* item = clipItemAt(scenePos)) {
                if (auto* track = dynamic_cast<te::AudioTrack*>(item->clip()->getTrack()))
                    editMgr_->splitTracksAt({ track }, time);
            }
            break;
        case EditTool::Eraser:
            if (auto* item = clipItemAt(scenePos))
                editMgr_->deleteClips(withLinkedClips({ item->clip() }), rippleEditing());
            else if (auto* block = blockItemAt(scenePos))
                removePlacements({ block->placementId() });
            break;
        default:
            break;
    }
}

void TimelineView::beginTimeSelection(QPointF scenePos)
{
    selectionAnchorBeat_ = snapper_.snapBeat(std::max(0.0, scenePos.x() / pixelsPerBeat_));
    selectionAnchorTrack_ = trackIndexAtSceneY(scenePos.y());
    scene_->clearSelection();
    selection_ = {};
    selection_.active = true;
    updateTimeSelection(scenePos);
}

void TimelineView::updateTimeSelection(QPointF scenePos)
{
    if (!selection_.active) return;
    const double beat = snapper_.snapBeat(std::max(0.0, scenePos.x() / pixelsPerBeat_));
    const int trackIdx = trackIndexAtSceneY(scenePos.y());
    selection_.startBeat = std::min(selectionAnchorBeat_, beat);
    selection_.endBeat = std::max(selectionAnchorBeat_, beat);

    selection_.tracks.clear();
    const auto tracks = getVisibleTracks();
    const int first = std::min(selectionAnchorTrack_, trackIdx);
    const int last = std::max(selectionAnchorTrack_, trackIdx);
    for (int i = std::max(0, first); i <= last && i < tracks.size(); ++i)
        selection_.tracks.push_back(tracks[i]->itemID);
    updateSelectionOverlay();
}

void TimelineView::clearTimeSelection()
{
    selection_ = {};
    updateSelectionOverlay();
}

void TimelineView::updateSelectionOverlay()
{
    int first = -1, last = -1;
    if (selection_.active) {
        const auto tracks = getVisibleTracks();
        for (int i = 0; i < tracks.size() && i < static_cast<int>(layout_.size()); ++i) {
            if (std::find(selection_.tracks.begin(), selection_.tracks.end(), tracks[i]->itemID)
                == selection_.tracks.end())
                continue;
            if (first < 0) first = i;
            last = i;
        }
    }
    if (first < 0 || selection_.endBeat <= selection_.startBeat) {
        if (selectionItem_) selectionItem_->setVisible(false);
        return;
    }

    if (!selectionItem_) {
        auto& theme = ThemeManager::instance().current();
        QColor fill = theme.accent;
        fill.setAlpha(50);
        QColor edge = theme.accent;
        edge.setAlpha(200);
        selectionItem_ = scene_->addRect(QRectF(), QPen(edge, 1.0), QBrush(fill));
        selectionItem_->setZValue(95);   // over clips and lanes, under the playhead
        selectionItem_->setAcceptedMouseButtons(Qt::NoButton);
    }
    const double y0 = layout_[size_t(first)].yOffset;
    const double y1 = layout_[size_t(last)].yOffset + layout_[size_t(last)].totalHeight();
    selectionItem_->setRect(selection_.startBeat * pixelsPerBeat_, y0,
                            (selection_.endBeat - selection_.startBeat) * pixelsPerBeat_, y1 - y0);
    selectionItem_->setVisible(true);
}

juce::Array<te::AudioTrack*> TimelineView::selectionTracks() const
{
    juce::Array<te::AudioTrack*> tracks;
    for (auto id : selection_.tracks)
        if (auto* t = editMgr_->findAudioTrack(id))
            tracks.add(t);
    return tracks;
}

tracktion::TimeRange TimelineView::selectionTimeRange() const
{
    auto& ts = editMgr_->edit()->tempoSequence;
    return { ts.toTime(tracktion::BeatPosition::fromBeats(selection_.startBeat)),
             ts.toTime(tracktion::BeatPosition::fromBeats(selection_.endBeat)) };
}

void TimelineView::deleteTimeSelection(bool ripple)
{
    if (!selection_.active || !editMgr_ || !editMgr_->edit()) return;
    editMgr_->deleteTimeRange(selectionTracks(), selectionTimeRange(), ripple);
    // After a ripple the audio under the selection has moved; it no longer
    // marks anything.
    if (ripple)
        clearTimeSelection();
}

void TimelineView::loopTimeSelection()
{
    if (!selection_.active || !editMgr_ || !editMgr_->edit()) return;
    auto& t = editMgr_->transport();
    const auto range = selectionTimeRange();
    t.loopPoint1 = range.getStart();
    t.loopPoint2 = range.getEnd();
    if (!editMgr_->isPunchEnabled())
        t.looping.setValue(true, nullptr);
    syncLoopStateFromTransport();
}

void TimelineView::deleteSelection(bool ripple)
{
    if (!editMgr_ || !editMgr_->edit()) return;
    if (selection_.active) {
        deleteTimeSelection(ripple);
        return;
    }
    std::vector<te::Clip*> clips;
    for (auto* item : clipItems_)
        if (item && item->isSelected() && item->clip())
            clips.push_back(item->clip());
    const auto placements = selectedPlacements();
    if (clips.empty() && placements.isEmpty()) return;
    // Clips first: removing placements rebuilds the clip items. Both in one
    // undo step (the placements join the clips' transaction).
    if (!clips.empty())
        editMgr_->deleteClips(withLinkedClips(clips), ripple);
    removePlacements(placements, clips.empty());
    emit selectedClipsDeleted();
}

void TimelineView::selectClipsAfterPlayhead()
{
    if (!editMgr_ || !editMgr_->edit()) return;
    const auto playhead = editMgr_->transport().getPosition();
    clearTimeSelection();
    for (auto* item : clipItems_)
        if (item->clip())
            item->setSelected(item->clip()->getPosition().getStart() >= playhead);
    const double playheadBeat = editMgr_->edit()->tempoSequence.toBeats(playhead).inBeats();
    for (auto* item : patternBlockItems_)
        item->setSelected(item->block().startBeat >= playheadBeat - 1.0e-6);
}

void TimelineView::nudgeSelection(int direction, bool fine)
{
    if (!editMgr_ || !editMgr_->edit()) return;
    double step = snapper_.gridIntervalBeats();
    if (step <= 0.0) step = 0.25;
    if (fine) step /= 4.0;
    const double delta = direction * step;

    std::vector<te::Clip*> clips;
    for (auto* item : clipItems_)
        if (item->isSelected() && item->clip())
            clips.push_back(item->clip());

    // Selected pattern blocks move as wholes (one undo step).
    std::vector<std::pair<int, double>> blocks;
    for (auto* item : patternBlockItems_)
        if (item->isSelected())
            blocks.emplace_back(item->placementId(), std::max(0.0, item->block().startBeat + delta));
    if (!blocks.empty() && patternMgr_ && clips.empty()) {
        editMgr_->edit()->getUndoManager().beginNewTransaction("Nudge");
        {
            PatternManager::ScopedExternalTransaction tx(*patternMgr_);
            for (auto& [pid, beat] : blocks) patternMgr_->movePlacement(pid, beat);
        }
        editMgr_->edit()->restartPlayback();
        return;
    }

    if (clips.empty()) {
        if (selection_.active) {
            const double len = selection_.endBeat - selection_.startBeat;
            selection_.startBeat = std::max(0.0, selection_.startBeat + delta);
            selection_.endBeat = selection_.startBeat + len;
            updateSelectionOverlay();
        }
        return;
    }

    auto& ts = editMgr_->edit()->tempoSequence;
    editMgr_->edit()->getUndoManager().beginNewTransaction("Nudge");
    for (auto* clip : withLinkedClips(clips)) {
        const double startBeat = ts.toBeats(clip->getPosition().getStart()).inBeats();
        const double newBeat = std::max(0.0, startBeat + delta);
        clip->setStart(ts.toTime(tracktion::BeatPosition::fromBeats(newBeat)), false, true);
    }
    editMgr_->edit()->restartPlayback();
    rebuildClips();
}

void TimelineView::copySelectedClips()
{
    if (!editMgr_ || !editMgr_->edit()) return;

    clipboardEntries_.clear();
    rangeClipboard_ = {};

    // A time selection copies what lies inside it on each selected track.
    if (selection_.active) {
        const auto range = selectionTimeRange();
        const auto visible = getVisibleTracks();
        const auto tracks = selectionTracks();
        if (tracks.isEmpty()) return;
        rangeClipboard_.valid = true;
        rangeClipboard_.startSecs = range.getStart().inSeconds();
        rangeClipboard_.lengthSecs = range.getLength().inSeconds();
        rangeClipboard_.firstTrack = std::max(0, visible.indexOf(tracks.getFirst()));
        for (int k = 0; k < tracks.size(); ++k) {
            for (auto* clip : tracks[k]->getClips()) {
                if (!clip->getPosition().time.overlaps(range)) continue;
                clip->flushStateToValueTree();
                rangeClipboard_.clips.emplace_back(k, clip->state.createCopy());
            }
        }
        return;
    }

    for (auto* item : clipItems_) {
        if (!item || !item->isSelected() || !item->clip()) continue;
        auto* clip = item->clip();
        clip->flushStateToValueTree();
        ClipboardEntry entry;
        entry.state = clip->state.createCopy();
        entry.trackOffset = item->trackIndex();
        clipboardEntries_.push_back(entry);
    }

    if (!clipboardEntries_.empty())
        clipboardSourceTrackIndex_ = clipboardEntries_.front().trackOffset;
}

void TimelineView::cutSelectedClips()
{
    copySelectedClips();
    if (rangeClipboard_.valid)
        deleteTimeSelection(rippleEditing());
    else if (!clipboardEntries_.empty())
        deleteSelectedClips();
}

void TimelineView::pasteClips()
{
    if (!editMgr_ || !editMgr_->edit()) return;

    // A copied range lands at the playhead, on the selected track (or the
    // tracks it came from) and those below, replacing what was there.
    if (rangeClipboard_.valid) {
        auto* edit = editMgr_->edit();
        auto* um = &edit->getUndoManager();
        const auto visible = getVisibleTracks();
        int firstTrack = rangeClipboard_.firstTrack;
        if (selectedTrack_ && visible.contains(selectedTrack_))
            firstTrack = visible.indexOf(selectedTrack_);

        const double at = edit->getTransport().getPosition().inSeconds();
        const double len = rangeClipboard_.lengthSecs;
        const double shift = at - rangeClipboard_.startSecs;
        const tracktion::TimeRange dest(tracktion::TimePosition::fromSeconds(at),
                                        tracktion::TimePosition::fromSeconds(at + len));
        um->beginNewTransaction("Paste");

        std::set<int> cleared;
        for (const auto& [offset, state] : rangeClipboard_.clips) {
            const int idx = firstTrack + offset;
            if (idx < 0 || idx >= visible.size()) continue;
            auto* track = visible[idx];
            if (cleared.insert(idx).second)
                track->deleteRegion(dest, nullptr);

            auto newState = state.createCopy();
            te::EditItemID::remapIDs(newState, nullptr, *edit);
            track->state.appendChild(newState, um);
            auto* clip = track->findClipForID(te::EditItemID::fromID(newState));
            if (!clip) continue;
            clip->setStart(clip->getPosition().getStart()
                               + tracktion::TimeDuration::fromSeconds(shift), false, true);
            // Keep only the part that was inside the copied range.
            const auto pos = clip->getPosition();
            if (pos.getStart() < dest.getStart())
                te::deleteRegion(*clip, { pos.getStart(), dest.getStart() });
            if (auto* still = track->findClipForID(te::EditItemID::fromID(newState));
                still && still->getPosition().getEnd() > dest.getEnd())
                te::deleteRegion(*still, { dest.getEnd(), still->getPosition().getEnd() });
        }
        edit->restartPlayback();
        rebuildClips();
        return;
    }

    if (clipboardEntries_.empty()) return;

    auto& transport = editMgr_->edit()->getTransport();
    auto playheadTime = transport.getPosition();
    auto& ts = editMgr_->edit()->tempoSequence;
    double playheadBeat = ts.toBeats(playheadTime).inBeats();

    auto tracks = getVisibleTracks();
    if (tracks.isEmpty()) return;

    for (auto& entry : clipboardEntries_) {
        int targetTrackIdx = entry.trackOffset;
        if (targetTrackIdx < 0) targetTrackIdx = 0;
        if (targetTrackIdx >= tracks.size()) targetTrackIdx = tracks.size() - 1;

        auto* dstTrack = dynamic_cast<te::ClipTrack*>(tracks[targetTrackIdx]);
        if (!dstTrack) continue;

        auto newState = entry.state.createCopy();
        te::EditItemID::remapIDs(newState, nullptr, *editMgr_->edit());

        dstTrack->state.appendChild(newState, &editMgr_->edit()->getUndoManager());
        auto newClipId = te::EditItemID::fromID(newState);

        if (auto* newClip = dstTrack->findClipForID(newClipId)) {
            newClip->setStart(ts.toTime(tracktion::BeatPosition::fromBeats(playheadBeat)),
                              false, true);
        }
    }

    rebuildClips();
}

void TimelineView::selectTrack(te::AudioTrack* track)
{
    selectedTrack_ = track;
    for (auto* h : trackHeaders_)
        h->setSelected(h->track() == track);

    emit trackSelected(track);
}

void TimelineView::setSelectedTrack(te::AudioTrack* track)
{
    selectTrack(track);
}

void TimelineView::clearTrackSelection()
{
    selectedTrack_ = nullptr;
    for (auto* h : trackHeaders_)
        h->setSelected(false);
}

void TimelineView::handleEmptyAreaDoubleClick(double sceneX, double sceneY)
{
    if (!editMgr_ || !editMgr_->edit()) return;

    // An empty pattern lane: place the current pattern there (with the Pen
    // tool the first click of the double-click already did).
    if (inPatternSection(sceneY)) {
        if (activeEditTool() != EditTool::Pen)
            placeCurrentPatternAt(sceneX, patternLaneAtSceneY(sceneY));
        return;
    }

    double beat = sceneX / pixelsPerBeat_;
    int trackIdx = trackIndexAtSceneY(sceneY);

    beat = snapper_.snapBeat(beat);
    if (beat < 0) beat = 0;

    auto tracks = getVisibleTracks();
    if (trackIdx < 0 || trackIdx >= tracks.size() || tracks.isEmpty()) return;

    auto* track = tracks[trackIdx];
    if (!editMgr_->isMidiTrack(track)) return;

    double beatsPerBar = editMgr_->getTimeSigNumerator();
    double barBeat = std::floor(beat / beatsPerBar) * beatsPerBar;

    auto* clip = editMgr_->addMidiClipToTrack(*track, barBeat, beatsPerBar);
    rebuildClips();

    if (clip) {
        selectClipItem(clip);
        emit editMgr_->midiClipDoubleClicked(clip);
    }
}

void TimelineView::handleBackgroundDragStarted(QPointF startScenePos)
{
    clearMidiClipDrawPreview();
    if (!editMgr_ || !editMgr_->edit())
        return;

    // Pattern lanes hold pattern blocks only.
    if (inPatternSection(startScenePos.y()))
        return;

    auto tracks = getVisibleTracks();
    if (tracks.isEmpty())
        return;

    const int trackIdx = trackIndexAtSceneY(startScenePos.y());
    if (trackIdx < 0 || trackIdx >= tracks.size())
        return;

    // Dragging over empty space draws a MIDI clip on a MIDI track (with the
    // Smart or Pen tool). Otherwise, and with Shift, the Smart tool selects a
    // time range.
    auto* track = tracks[trackIdx];
    const bool shift = QGuiApplication::keyboardModifiers() & Qt::ShiftModifier;
    if (!editMgr_->isMidiTrack(track) || (shift && activeEditTool() == EditTool::Smart)) {
        if (activeEditTool() == EditTool::Smart) {
            rangeFromBackground_ = true;
            beginTimeSelection(startScenePos);
        }
        return;
    }

    midiClipDrawTrack_ = track;
    midiClipDrawStartBeat_ = snapper_.snapBeat(startScenePos.x() / pixelsPerBeat_);
    if (midiClipDrawStartBeat_ < 0.0)
        midiClipDrawStartBeat_ = 0.0;
    isMidiClipDrawActive_ = true;

    auto& theme = ThemeManager::instance().current();
    QPen pen(theme.accent, 1.25, Qt::DashLine);
    QColor fill = theme.midiClipBody;
    fill.setAlpha(95);

    double previewH = (trackIdx < static_cast<int>(layout_.size())) ? layout_[trackIdx].clipRowHeight : trackHeight_;
    midiClipDrawPreviewItem_ = scene_->addRect(0, 0, 1.0, previewH - 2.0, pen, QBrush(fill));
    midiClipDrawPreviewItem_->setZValue(1.2);
    midiClipDrawPreviewItem_->setPos(midiClipDrawStartBeat_ * pixelsPerBeat_,
                                     trackYOffset(trackIdx));
}

void TimelineView::handleBackgroundDragUpdated(QPointF, QPointF currentScenePos)
{
    if (rangeFromBackground_) {
        updateTimeSelection(currentScenePos);
        return;
    }
    if (!isMidiClipDrawActive_ || !midiClipDrawPreviewItem_ || !midiClipDrawTrack_)
        return;

    auto tracks = getVisibleTracks();
    int trackIdx = -1;
    for (int i = 0; i < tracks.size(); ++i) {
        if (tracks[i] == midiClipDrawTrack_) {
            trackIdx = i;
            break;
        }
    }
    if (trackIdx < 0) {
        clearMidiClipDrawPreview();
        return;
    }

    double endBeat = snapper_.snapBeat(currentScenePos.x() / pixelsPerBeat_);
    if (endBeat < 0.0)
        endBeat = 0.0;

    const double leftBeat = std::min(midiClipDrawStartBeat_, endBeat);
    const double rightBeat = std::max(midiClipDrawStartBeat_, endBeat);
    const double widthPx = std::max(1.0, (rightBeat - leftBeat) * pixelsPerBeat_);

    double previewH = (trackIdx < static_cast<int>(layout_.size())) ? layout_[trackIdx].clipRowHeight : trackHeight_;
    midiClipDrawPreviewItem_->setRect(0, 0, widthPx, previewH - 2.0);
    midiClipDrawPreviewItem_->setPos(leftBeat * pixelsPerBeat_, trackYOffset(trackIdx));

    const double rightEdgePx = rightBeat * pixelsPerBeat_ + 120.0;
    QRectF sceneRect = scene_->sceneRect();
    if (rightEdgePx > sceneRect.width())
        scene_->setSceneRect(0, 0, rightEdgePx, sceneRect.height());
}

void TimelineView::handleBackgroundDragFinished(QPointF, QPointF endScenePos)
{
    if (rangeFromBackground_) {
        rangeFromBackground_ = false;
        updateTimeSelection(endScenePos);
        if (selection_.endBeat - selection_.startBeat < 1e-6)
            clearTimeSelection();
        return;
    }
    if (!editMgr_ || !editMgr_->edit() || !isMidiClipDrawActive_ || !midiClipDrawTrack_) {
        clearMidiClipDrawPreview();
        return;
    }

    double endBeat = snapper_.snapBeat(endScenePos.x() / pixelsPerBeat_);
    if (endBeat < 0.0)
        endBeat = 0.0;

    const double startBeat = std::min(midiClipDrawStartBeat_, endBeat);
    const double draggedLengthBeats = std::abs(endBeat - midiClipDrawStartBeat_);
    double minLengthBeats = snapper_.gridIntervalBeats();
    if (minLengthBeats <= 0.0)
        minLengthBeats = 0.25;
    const double clipLengthBeats = std::max(draggedLengthBeats, minLengthBeats);

    auto* clip = editMgr_->addMidiClipToTrack(*midiClipDrawTrack_, startBeat, clipLengthBeats);
    clearMidiClipDrawPreview();
    rebuildClips();

    if (clip) {
        selectClipItem(clip);
        emit editMgr_->midiClipDoubleClicked(clip);
    }
}

void TimelineView::clearMidiClipDrawPreview()
{
    if (midiClipDrawPreviewItem_ && scene_) {
        scene_->removeItem(midiClipDrawPreviewItem_);
        delete midiClipDrawPreviewItem_;
    }
    midiClipDrawPreviewItem_ = nullptr;
    midiClipDrawTrack_ = nullptr;
    midiClipDrawStartBeat_ = 0.0;
    isMidiClipDrawActive_ = false;
}

void TimelineView::selectClipItem(te::Clip* clip)
{
    for (auto* item : clipItems_) {
        if (!item)
            continue;
        item->setSelected(item->clip() == clip);
    }
}

// ── Pattern lanes ───────────────────────────────────────────────────────────

namespace {

// What the lanes section shows, as one string: a refresh after a pattern
// signal rebuilds only when it changed.
QString patternLanesKey(const QVector<playlist::PatternBlock>& blocks,
                        const std::unordered_map<int, Pattern>& patterns)
{
    QString key;
    std::set<int> used;
    for (const auto& b : blocks) {
        key += QString::number(b.placementId) + QLatin1Char('/') + QString::number(b.patternId)
             + QLatin1Char('/') + QString::number(b.lane) + QLatin1Char('@')
             + QString::number(b.startBeat, 'f', 5) + QLatin1Char('+') + QString::number(b.lengthBeats, 'f', 5)
             + QLatin1Char('"') + b.name + QLatin1Char('"') + QString::number(b.colour.rgba(), 16)
             + (b.muted ? QLatin1Char('m') : QLatin1Char('-')) + QLatin1Char(';');
        used.insert(b.patternId);
    }
    for (int id : used)
        if (auto it = patterns.find(id); it != patterns.end())
            key += QLatin1Char('[') + QString::number(id) + QLatin1Char(']')
                 + playlist::patternPreviewKey(it->second);
    return key;
}

std::unordered_map<int, Pattern> patternsById(const PatternManager& pm)
{
    std::unordered_map<int, Pattern> out;
    for (const auto& p : pm.patterns()) out.emplace(p.id, p);
    return out;
}

} // namespace

void TimelineView::setPatternManager(PatternManager* patterns)
{
    if (patternMgr_ == patterns) return;
    if (patternMgr_) disconnect(patternMgr_, nullptr, this, nullptr);
    patternMgr_ = patterns;
    previewCache_.clear();
    shownPatternKey_.clear();
    if (patterns) {
        connect(patterns, &PatternManager::patternsChanged, this, [this]() { schedulePatternRefresh(); });
        connect(patterns, &PatternManager::patternChanged, this, [this](int) { schedulePatternRefresh(); });
        connect(patterns, &PatternManager::placementsChanged, this, [this]() { schedulePatternRefresh(); });
        connect(patterns, &PatternManager::playlistLanesChanged, this, [this]() { schedulePatternRefresh(); });
    }
    onTracksChanged();
}

void TimelineView::setShowChannelTracks(bool show)
{
    if (show == showChannelTracks_) return;
    showChannelTracks_ = show;
    QSettings().setValue(QString::fromLatin1(playlist::kShowChannelTracksKey), show);
    onTracksChanged();
    emit showChannelTracksChanged(show);
}

QVector<int> TimelineView::selectedPlacements() const
{
    QVector<int> out;
    for (auto* item : patternBlockItems_)
        if (item->isSelected()) out.push_back(item->placementId());
    return out;
}

QVector<EditManager::DisplayItem> TimelineView::shownDisplayItems() const
{
    if (!editMgr_ || !editMgr_->edit()) return {};
    return playlist::shownDisplayItems(*editMgr_, patternMgr_.data(), showChannelTracks_,
                                       editMgr_->getDisplayItems());
}

double TimelineView::patternLaneHeight() const
{
    // Follows the track height, so Alt+wheel zooms the lanes too.
    return std::round(std::clamp(trackHeight_ * 0.55, 30.0, 140.0));
}

int TimelineView::patternLaneAtSceneY(double sceneY) const
{
    if (patternLaneCount_ <= 0) return -1;
    const int lane = int(std::floor(sceneY / patternLaneHeight()));
    return std::clamp(lane, 0, patternLaneCount_ - 1);
}

PatternBlockItem* TimelineView::blockItemAt(QPointF scenePos) const
{
    for (auto* item : scene_->items(scenePos))
        if (item && item->type() == PatternBlockItem::Type)
            return static_cast<PatternBlockItem*>(item);
    return nullptr;
}

QPixmap TimelineView::patternPreview(const Pattern& p, QSize size)
{
    if (size.width() < 2 || size.height() < 2) return {};
    const qreal dpr = graphicsView_ ? graphicsView_->devicePixelRatioF() : 1.0;
    // A long pattern zoomed in would need a pixmap wider than Qt allows (and
    // tens of MB): render at most 4096 device pixels wide; the block
    // stretches it.
    const int maxLogicalWidth = std::max(2, int(4096.0 / std::max<qreal>(1.0, dpr)));
    size.setWidth(std::min(size.width(), maxLogicalWidth));
    const QString key = playlist::patternPreviewKey(p) + QStringLiteral("@%1x%2x%3")
                            .arg(size.width()).arg(size.height()).arg(dpr);
    auto& entry = previewCache_[p.id];
    if (entry.key != key || entry.pixmap.isNull()) {
        entry.key = key;
        entry.pixmap = PatternBlockItem::renderPreview(p, size, p.colour, dpr);
    }
    return entry.pixmap;
}

void TimelineView::buildPatternBlocks(double /*sceneWidth*/, const std::vector<int>& selected)
{
    shownPatternKey_.clear();
    if (!patternMgr_ || patternLaneCount_ <= 0) {
        previewCache_.clear();
        return;
    }
    const auto byId = patternsById(*patternMgr_);
    shownPatternKey_ = patternLanesKey(patternBlocks_, byId) + playlist::laneStateKey(patternLaneInfos_);

    // Previews of patterns that are gone or no longer placed.
    std::set<int> placed;
    for (const auto& b : patternBlocks_) placed.insert(b.patternId);
    for (auto it = previewCache_.begin(); it != previewCache_.end();)
        it = placed.count(it->first) ? std::next(it) : previewCache_.erase(it);

    // The block never changes the project itself: everything it asks for
    // runs from the event loop, as it rebuilds the playlist (deleting the
    // block that asked).
    PatternBlockItem::Callbacks cb;
    cb.laneAtY = [this](double y) { return patternLaneAtSceneY(y); };
    cb.laneTop = [this](int lane) { return lane * patternLaneHeight(); };
    cb.dropped = [this](int placementId, double beat, int lane, bool duplicate) {
        // Dragging one of several selected blocks moves (or copies) them all
        // by the same offset, like clips; otherwise just the one dragged.
        struct Moved { int id; double start; int lane; };
        std::vector<Moved> moved;
        const PatternBlockItem* dragged = nullptr;
        for (auto* item : patternBlockItems_)
            if (item->placementId() == placementId) dragged = item;
        if (!dragged) return;
        const bool group = dragged->isSelected();
        for (auto* item : patternBlockItems_)
            if (group ? item->isSelected() : item == dragged)
                moved.push_back({ item->placementId(), item->block().startBeat, item->block().lane });
        double dBeat = beat - dragged->block().startBeat;
        int dLane = lane - dragged->block().lane;
        // The group keeps its shape at the song start and the first lane.
        for (const auto& m : moved) {
            dBeat = std::max(dBeat, -m.start);
            dLane = std::max(dLane, -m.lane);
        }
        QTimer::singleShot(0, this, [this, moved, dBeat, dLane, duplicate]() {
            if (!patternMgr_ || !editMgr_ || !editMgr_->edit()) return;
            editMgr_->edit()->getUndoManager().beginNewTransaction(
                duplicate ? (moved.size() > 1 ? "Duplicate Pattern Placements" : "Duplicate Pattern Placement")
                          : (moved.size() > 1 ? "Move Pattern Placements" : "Move Pattern Placement"));
            std::vector<int> select;
            {
                // One undo step for the whole drop.
                PatternManager::ScopedExternalTransaction tx(*patternMgr_);
                for (const auto& m : moved) {
                    const double start = std::max(0.0, m.start + dBeat);
                    const int toLane = std::clamp(m.lane + dLane, 0, PatternManager::kMaxPlaylistLane);
                    if (duplicate) {
                        const int id = patternMgr_->duplicatePlacement(m.id, start, toLane);
                        if (id > 0) select.push_back(id);
                    } else if (patternMgr_->movePlacement(m.id, start, toLane)) {
                        select.push_back(m.id);
                    }
                }
            }
            if (!select.empty()) pendingSelectedPlacements_ = std::move(select);
            editMgr_->edit()->restartPlayback();
        });
    };
    cb.openRequested = [this](int patternId) {
        QTimer::singleShot(0, this, [this, patternId]() { openPattern(patternId); });
    };
    cb.menuRequested = [this](int placementId, QPoint screenPos) {
        QTimer::singleShot(0, this, [this, placementId, screenPos]() { showPlacementMenu(placementId, screenPos); });
    };

    const double laneH = patternLaneHeight();
    for (const auto& b : patternBlocks_) {
        auto it = byId.find(b.patternId);
        if (it == byId.end()) continue;
        const double w = std::max(2.0, b.lengthBeats * pixelsPerBeat_);
        const double h = std::max(4.0, laneH - 2.0);
        const double th = PatternBlockItem::titleHeight(h);
        const QPixmap preview = patternPreview(it->second, QSize(int(w - 2.0), int(h - th - 2.0)));
        auto* item = new PatternBlockItem(b, pixelsPerBeat_, laneH, preview, &snapper_, cb);
        item->setPos(b.startBeat * pixelsPerBeat_, b.lane * laneH + 1.0);
        item->setZValue(1);
        scene_->addItem(item);
        if (std::find(selected.begin(), selected.end(), b.placementId) != selected.end())
            item->setSelected(true);
        patternBlockItems_.push_back(item);
    }
}

QString TimelineView::patternViewKey() const
{
    if (!patternMgr_) return {};
    const auto blocks = playlist::patternBlocks(*patternMgr_);
    const int count = playlist::laneCount(blocks, patternMgr_->usedPlaylistLaneCount());
    return patternLanesKey(blocks, patternsById(*patternMgr_))
         + playlist::laneStateKey(patternMgr_->playlistLanes(count));
}

void TimelineView::schedulePatternRefresh()
{
    if (patternRefreshScheduled_) return;
    patternRefreshScheduled_ = true;
    QTimer::singleShot(0, this, [this]() {
        patternRefreshScheduled_ = false;
        if (!editMgr_ || !editMgr_->edit() || insideTracksChanged_) return;
        // A channel track that started or stopped holding only pattern clips.
        if (!trackHeadersMatchVisibleTracks()) {
            onTracksChanged();
            return;
        }
        if (patternViewKey() != shownPatternKey_)
            rebuildClips();
    });
}

void TimelineView::openPattern(int patternId)
{
    if (!patternMgr_ || !patternMgr_->patternExists(patternId)) return;
    patternMgr_->setCurrentPattern(patternId);
    emit patternOpenRequested(patternId);
}

void TimelineView::placeCurrentPatternAt(double sceneX, int lane)
{
    if (!patternMgr_ || !editMgr_ || !editMgr_->edit()) return;
    const int id = patternMgr_->currentPattern();
    const auto p = id > 0 ? patternMgr_->pattern(id) : std::nullopt;
    if (!p) {
        emit statusMessage("No pattern to place: make one in the Channel Rack (F6) first", 5000);
        return;
    }
    // At the start of the bar clicked.
    const double beatsPerBar = std::max(1, editMgr_->getTimeSigNumerator());
    const double beat = std::max(0.0, sceneX / pixelsPerBeat_);
    const double start = std::floor(beat / beatsPerBar + 1.0e-9) * beatsPerBar;
    const int placementId = patternMgr_->placePattern(id, start, std::max(0, lane));
    if (placementId <= 0) {
        emit statusMessage(QString("Could not place \"%1\"").arg(p->name), 4000);
        return;
    }
    pendingSelectedPlacements_ = { placementId };
    editMgr_->edit()->restartPlayback();
}

bool TimelineView::removePlacements(const QVector<int>& placementIds, bool newTransaction)
{
    if (!patternMgr_ || placementIds.isEmpty() || !editMgr_ || !editMgr_->edit()) return false;
    if (newTransaction)
        editMgr_->edit()->getUndoManager().beginNewTransaction(
            placementIds.size() > 1 ? "Delete Pattern Placements" : "Remove Pattern Placement");
    bool any = false;
    {
        PatternManager::ScopedExternalTransaction tx(*patternMgr_);
        for (int id : placementIds)
            any = patternMgr_->removePlacement(id) || any;
    }
    if (any && editMgr_->edit()) editMgr_->edit()->restartPlayback();
    return any;
}

void TimelineView::showPlacementMenu(int placementId, QPoint screenPos)
{
    if (!patternMgr_) return;
    std::optional<playlist::PatternBlock> found;
    for (const auto& b : patternBlocks_)
        if (b.placementId == placementId) { found = b; break; }
    if (!found) return;
    const auto block = *found;
    const auto selected = selectedPlacements();
    const bool many = selected.size() > 1 && selected.contains(placementId);

    QMenu menu;
    menu.setAccessibleName("Pattern Block Menu");
    menu.addAction(QString("Open \"%1\" in Channel Rack").arg(block.name),
                   [this, block]() { openPattern(block.patternId); });
    menu.addSeparator();
    menu.addAction("Duplicate After", [this, block]() {
        if (!patternMgr_) return;
        const int id = patternMgr_->duplicatePlacement(block.placementId, block.startBeat + block.lengthBeats,
                                                       block.lane);
        if (id > 0) pendingSelectedPlacements_ = { id };
    });
    menu.addAction("Make Unique", [this, block]() {
        if (!patternMgr_) return;
        const int id = patternMgr_->makePlacementUnique(block.placementId);
        if (id <= 0) {
            emit statusMessage("Could not make the pattern unique", 4000);
            return;
        }
        patternMgr_->setCurrentPattern(id);
        if (auto p = patternMgr_->pattern(id))
            emit statusMessage(QString("This placement now plays its own pattern, \"%1\"").arg(p->name), 4000);
    });
    menu.addAction("Rename Pattern...", [this, block]() {
        if (!patternMgr_) return;
        const auto p = patternMgr_->pattern(block.patternId);
        if (!p) return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Rename Pattern", "Pattern name:",
                                                   QLineEdit::Normal, p->name, &ok);
        if (ok && patternMgr_ && !name.trimmed().isEmpty())
            patternMgr_->renamePattern(block.patternId, name);
    });
    menu.addAction("Change Pattern Colour...", [this, block]() {
        QTimer::singleShot(0, this, [this, id = block.patternId]() { choosePatternColour(id); });
    });
    menu.addSeparator();
    menu.addAction(many ? QString("Delete %1 Placements").arg(selected.size()) : QString("Delete"),
                   [this, block, many, selected]() {
                       if (removePlacements(many ? selected : QVector<int>{ block.placementId }))
                           emit selectedClipsDeleted();
                   });
    menu.exec(screenPos);
}

void TimelineView::deferLaneEdit(std::function<void(PatternManager&)> edit, bool restartPlayback)
{
    QTimer::singleShot(0, this, [this, edit = std::move(edit), restartPlayback]() {
        if (!patternMgr_ || !editMgr_ || !editMgr_->edit()) return;
        edit(*patternMgr_);
        if (restartPlayback && editMgr_->edit()) editMgr_->edit()->restartPlayback();
    });
}

void TimelineView::chooseLaneColour(int lane)
{
    if (!patternMgr_ || lane < 0) return;
    const auto info = patternMgr_->playlistLane(lane);
    const QColor start = playlist::laneColour(info, ThemeManager::instance().current().accent.darker(130));
    const QColor c = QColorDialog::getColor(start, this, QString("Colour of \"%1\"").arg(info.name));
    if (c.isValid() && patternMgr_) patternMgr_->setPlaylistLaneColour(lane, c);
}

void TimelineView::choosePatternColour(int patternId)
{
    if (!patternMgr_) return;
    const auto p = patternMgr_->pattern(patternId);
    if (!p) return;
    const QColor c = QColorDialog::getColor(p->colour, this, QString("Colour of \"%1\"").arg(p->name));
    if (c.isValid() && patternMgr_) patternMgr_->setPatternColour(patternId, c);
}

void TimelineView::showLaneMenu(int lane, double sceneX, QPoint screenPos)
{
    QMenu menu;
    menu.setAccessibleName("Playlist Lane Menu");
    const bool haveLane = patternMgr_ && lane >= 0;
    const auto info = haveLane ? patternMgr_->playlistLane(lane) : PlaylistLaneInfo{};
    int blocksOnLane = 0;
    QVector<int> lanePlacements;
    for (const auto& b : patternBlocks_)
        if (b.lane == lane) { ++blocksOnLane; lanePlacements.push_back(b.placementId); }

    if (haveLane) {
        auto* title = menu.addAction(info.name);
        title->setEnabled(false);
        menu.addAction("Rename...", [this, lane]() {
            QTimer::singleShot(0, this, [this, lane]() {
                if (patternLaneHeader_) patternLaneHeader_->startRename(lane);
            });
        });
        menu.addAction("Change Colour...", [this, lane]() {
            QTimer::singleShot(0, this, [this, lane]() { chooseLaneColour(lane); });
        });
        auto* reset = menu.addAction("Reset Name and Colour", [this, lane]() {
            deferLaneEdit([lane](PatternManager& pm) { pm.resetPlaylistLane(lane); });
        });
        reset->setEnabled(info.customName || info.colour.isValid());
        menu.addSeparator();
        auto* mute = menu.addAction("Mute");
        mute->setCheckable(true);
        mute->setChecked(info.muted);
        connect(mute, &QAction::triggered, this, [this, lane](bool on) {
            deferLaneEdit([lane, on](PatternManager& pm) { pm.setPlaylistLaneMuted(lane, on); });
        });
        auto* solo = menu.addAction("Solo");
        solo->setCheckable(true);
        solo->setChecked(info.solo);
        connect(solo, &QAction::triggered, this, [this, lane](bool on) {
            deferLaneEdit([lane, on](PatternManager& pm) { pm.setPlaylistLaneSolo(lane, on); });
        });
        menu.addSeparator();
        auto* selectAll = menu.addAction(QString("Select All Blocks on Track (%1)").arg(blocksOnLane),
                                         [this, lanePlacements]() {
            for (auto* item : patternBlockItems_)
                item->setSelected(lanePlacements.contains(item->placementId()));
        });
        selectAll->setEnabled(blocksOnLane > 0);
        menu.addAction("Insert Track Above", [this, lane]() {
            deferLaneEdit([lane](PatternManager& pm) { pm.insertPlaylistLane(lane); }, true);
        });
        auto* up = menu.addAction("Move Track Up", [this, lane]() {
            deferLaneEdit([lane](PatternManager& pm) { pm.movePlaylistLane(lane, lane - 1); }, true);
        });
        up->setEnabled(lane > 0);
        auto* down = menu.addAction("Move Track Down", [this, lane]() {
            deferLaneEdit([lane](PatternManager& pm) { pm.movePlaylistLane(lane, lane + 1); }, true);
        });
        down->setEnabled(lane + 1 < patternLaneCount_);
        menu.addAction(blocksOnLane > 0 ? QString("Delete Track and Its %1 Block%2")
                                              .arg(blocksOnLane).arg(blocksOnLane == 1 ? "" : "s")
                                        : QString("Delete Track"),
                       [this, lane]() {
            deferLaneEdit([lane](PatternManager& pm) { pm.removePlaylistLane(lane); }, true);
        });
        menu.addSeparator();
    }

    const int cur = patternMgr_ ? patternMgr_->currentPattern() : 0;
    const auto p = cur > 0 ? patternMgr_->pattern(cur) : std::nullopt;
    auto* place = menu.addAction(p ? QString("Place \"%1\" Here").arg(p->name) : QString("Place Current Pattern Here"),
                                 [this, sceneX, lane]() { placeCurrentPatternAt(sceneX, lane); });
    place->setEnabled(p.has_value() && lane >= 0);
    menu.addSeparator();
    auto* show = menu.addAction("Show Channel Tracks");
    show->setCheckable(true);
    show->setChecked(showChannelTracks_);
    show->setToolTip("Also show the channels' own tracks (their pattern clips, automation, takes)");
    connect(show, &QAction::toggled, this, [this](bool on) {
        QTimer::singleShot(0, this, [this, on]() { setShowChannelTracks(on); });
    });
    menu.exec(screenPos);
}

} // namespace OpenDaw
