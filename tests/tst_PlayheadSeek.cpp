// Moving the playhead in the playlist (TimelineView), offscreen, with real
// mouse events delivered to the widget under the point (so a widget lying
// over the ruler, or a scene item keeping the mouse, would be caught):
// clicking / dragging the ruler seeks and the drawn playhead follows; clicks
// in the pattern lanes and the clip area leave the ruler working; a ruler
// click in Pattern mode switches to Song mode (FL); the end-of-song stop only
// fires when playback runs across the end (playing from past the end, or
// seeking past it while playing, keeps rolling); the ruler stays lined up with
// the scene after zoom and scroll.

#include "TestHarness.h"

#include "ai/AiIds.h"
#include "engine/EditManager.h"
#include "engine/PatternManager.h"
#include "ui/timeline/PatternBlockItem.h"
#include "ui/timeline/PatternLaneHeader.h"
#include "ui/timeline/PlaylistLanes.h"
#include "ui/timeline/TimeRuler.h"
#include "ui/timeline/TimelineView.h"

#include <QApplication>
#include <QGraphicsLineItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest>
#include <cmath>

using namespace OpenDaw;
using OpenDaw::Test::harness;
using OpenDaw::Test::TestHarness;

namespace {

PatternManager& pm() { return harness().patternManager(); }
EditManager& em() { return harness().editManager(); }

QVector<PatternStep> row(const QString& pattern)
{
    QVector<PatternStep> steps(pattern.size());
    for (int i = 0; i < pattern.size(); ++i) steps[i].on = pattern[i] == QLatin1Char('x');
    return steps;
}

double transportBeat()
{
    auto& e = harness().edit();
    return e.tempoSequence.toBeats(e.getTransport().getPosition()).inBeats();
}

void setTransportBeat(double beat)
{
    auto& e = harness().edit();
    e.getTransport().setPosition(e.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(beat)));
}

// The deepest widget under `viewPos` (a point in the view's coordinates):
// what a real click there reaches.
QWidget* widgetAt(QWidget& view, QPoint viewPos)
{
    QWidget* w = view.childAt(viewPos);
    return w ? w : &view;
}

void sendMouse(QWidget* w, QEvent::Type type, QPoint pos, Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent ev(type, QPointF(pos), QPointF(w->mapToGlobal(pos)), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(w, &ev);
}

// Press + release at a point of the view, on whatever widget is there.
QWidget* clickAt(QWidget& view, QPoint viewPos)
{
    QWidget* w = widgetAt(view, viewPos);
    const QPoint local = w->mapFrom(&view, viewPos);
    sendMouse(w, QEvent::MouseButtonPress, local, Qt::LeftButton, Qt::LeftButton);
    sendMouse(w, QEvent::MouseButtonRelease, local, Qt::LeftButton, Qt::NoButton);
    return w;
}

// Starts the song transport; false when it does not start (no audio device).
bool startPlaying()
{
    auto& transport = harness().edit().getTransport();
    transport.play(false);
    for (int i = 0; i < 40 && !transport.isPlaying(); ++i) TestHarness::pump(50);
    TestHarness::pump(100);
    return transport.isPlaying();
}

void stopPlaying()
{
    harness().edit().getTransport().stop(false, false);
    TestHarness::pump(100);
}

} // namespace

class TestPlayheadSeek : public QObject {
    Q_OBJECT

    te::AudioTrack* kick_ = nullptr;
    te::AudioTrack* snare_ = nullptr;
    int pattern_ = 0;

    // Two channels and a one-bar pattern placed at bar 1 (lane 0) and bar 3
    // (lane 1): the song ends at beat 12, and the channel tracks only hold
    // pattern clips, so they are hidden.
    bool setUpProject()
    {
        const QJsonObject k = harness().call("create_midi_track", QJsonObject{{"name", "Kick"}});
        kick_ = harness().trackById(TestHarness::findId(k, ids::kTrack));
        const QJsonObject s = harness().call("create_midi_track", QJsonObject{{"name", "Snare"}});
        snare_ = harness().trackById(TestHarness::findId(s, ids::kTrack));
        if (!kick_ || !snare_) return false;
        pattern_ = pm().createPattern("Beat");
        if (pattern_ <= 0) return false;
        if (!pm().setChannelSteps(pattern_, kick_->itemID, row("x...x...x...x..."))) return false;
        if (!pm().setChannelSteps(pattern_, snare_->itemID, row("....x.......x..."))) return false;
        return pm().placePattern(pattern_, 0.0, 0) > 0 && pm().placePattern(pattern_, 8.0, 1) > 0;
    }

    struct Playlist {
        std::unique_ptr<TimelineView> view;
        TimeRuler* ruler = nullptr;
        QGraphicsView* gv = nullptr;
        QGraphicsLineItem* playheadLine = nullptr;
    };

    Playlist makePlaylist()
    {
        QSettings().setValue(QString::fromLatin1(playlist::kShowChannelTracksKey), false);
        Playlist p;
        p.view = std::make_unique<TimelineView>(&em());
        p.view->resize(1400, 800);
        p.view->setPatternManager(&pm());
        p.view->setEditTool(EditTool::Smart);
        p.view->snapper().setMode(SnapMode::Beat);
        p.view->show();
        TestHarness::pump(80);
        p.ruler = p.view->findChild<TimeRuler*>();
        p.gv = p.view->findChild<QGraphicsView*>();
        if (p.gv && p.gv->scene())
            for (auto* item : p.gv->scene()->items())
                if (auto* line = qgraphicsitem_cast<QGraphicsLineItem*>(item); line && line->zValue() == 100.0)
                    p.playheadLine = line;
        return p;
    }

    // The point of the view on the ruler at `beat` (vertically centred).
    static QPoint rulerPoint(const Playlist& p, double beat)
    {
        const double x = beat * p.view->pixelsPerBeat() - p.ruler->scrollX();
        return p.ruler->mapTo(p.view.get(), QPoint(int(std::lround(x)), p.ruler->height() / 2));
    }

    // Clicks the ruler at `beat` through whatever widget is at that point
    // and checks that the click reached the ruler.
    static void clickRuler(const Playlist& p, double beat, const QString& where)
    {
        QWidget* hit = clickAt(*p.view, rulerPoint(p, beat));
        QVERIFY2(hit == p.ruler, qPrintable(QStringLiteral("%1: the click reached %2 (%3), not the ruler")
                                                .arg(where, hit->metaObject()->className(), hit->accessibleName())));
    }

    // Clicks the ruler at `beat` (transport stopped) and checks the
    // transport, the ruler playhead and the scene playhead line.
    static void checkRulerSeek(const Playlist& p, double beat, const QString& where)
    {
        clickRuler(p, beat, where);
        QVERIFY2(std::abs(transportBeat() - beat) < 1.0e-6,
                 qPrintable(QStringLiteral("%1: transport at beat %2 after clicking beat %3")
                                .arg(where).arg(transportBeat()).arg(beat)));
        // The engine must not take it back (it updates the position from the
        // playhead 200 ms after the last user move).
        TestHarness::pump(400);
        QVERIFY2(std::abs(transportBeat() - beat) < 1.0e-6,
                 qPrintable(QStringLiteral("%1: transport went back to beat %2 after seeking to %3")
                                .arg(where).arg(transportBeat()).arg(beat)));
        QCOMPARE(p.ruler->playheadBeat(), beat);
        QCOMPARE(p.playheadLine->line().x1(), beat * p.view->pixelsPerBeat());
    }

private slots:
    void init()
    {
        harness().resetProject();
        kick_ = snare_ = nullptr;
        pattern_ = 0;
        em().setStopAtEndOfSong(true);
    }

    void cleanup()
    {
        if (harness().edit().getTransport().isPlaying()) stopPlaying();
        pm().setMode(PatternManager::Mode::Pattern);   // the app's default
    }

    void rulerClickSeeksAndPlayheadFollows()
    {
        QVERIFY(setUpProject());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);
        QVERIFY(p.view->patternLaneCount() > 0);

        // Nothing lies over the ruler (the lanes' header sits below it).
        auto* laneHeader = p.view->findChild<PatternLaneHeader*>();
        QVERIFY(laneHeader && !laneHeader->isHidden());
        const QRect rulerRect(p.ruler->mapTo(p.view.get(), QPoint(0, 0)), p.ruler->size());
        const QRect laneHeaderRect(laneHeader->mapTo(p.view.get(), QPoint(0, 0)), laneHeader->size());
        QVERIFY(!rulerRect.intersects(laneHeaderRect));

        checkRulerSeek(p, 20.0, "bar 6");
        checkRulerSeek(p, 4.0, "bar 2");
        p.view->setPixelsPerBeat(10.0);   // bar 24 in view
        TestHarness::pump(50);
        checkRulerSeek(p, 92.0, "bar 24");
        checkRulerSeek(p, 0.0, "bar 1");
    }

    void rulerDragScrubs()
    {
        QVERIFY(setUpProject());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);
        QWidget* w = widgetAt(*p.view, rulerPoint(p, 8.0));
        QCOMPARE(w, static_cast<QWidget*>(p.ruler));
        const double tolerance = 0.5 / p.view->pixelsPerBeat() + 1.0e-6;   // half a pixel
        auto at = [&](double beat) { return w->mapFrom(p.view.get(), rulerPoint(p, beat)); };
        sendMouse(w, QEvent::MouseButtonPress, at(8.0), Qt::LeftButton, Qt::LeftButton);
        QCOMPARE(transportBeat(), 8.0);
        sendMouse(w, QEvent::MouseMove, at(12.0), Qt::NoButton, Qt::LeftButton);
        QVERIFY(std::abs(transportBeat() - 12.0) < tolerance);
        sendMouse(w, QEvent::MouseMove, at(26.0), Qt::NoButton, Qt::LeftButton);
        QVERIFY(std::abs(transportBeat() - 26.0) < tolerance);
        sendMouse(w, QEvent::MouseButtonRelease, at(26.0), Qt::LeftButton, Qt::NoButton);
        TestHarness::pump(400);
        QVERIFY2(std::abs(transportBeat() - 26.0) < tolerance,
                 qPrintable(QStringLiteral("scrubbed to 26, transport at %1").arg(transportBeat())));
        QVERIFY(std::abs(p.ruler->playheadBeat() - 26.0) < tolerance);
    }

    void clicksInLanesAndClipAreaKeepTheRulerWorking()
    {
        QVERIFY(setUpProject());
        QVERIFY(em().addAudioTrack());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);
        const double ppb = p.view->pixelsPerBeat();

        PatternBlockItem* block = nullptr;
        for (auto* item : p.gv->scene()->items())
            if (item->type() == PatternBlockItem::Type) block = static_cast<PatternBlockItem*>(item);
        QVERIFY(block);
        const double laneH = block->rect().height() + 2.0;
        auto viewPointOfScene = [&](QPointF scenePos) {
            return p.gv->viewport()->mapTo(p.view.get(), p.gv->mapFromScene(scenePos));
        };
        const QPoint emptyLane = viewPointOfScene(QPointF(20.25 * ppb, 0.5 * laneH));   // lane 0, no block
        const QPoint onBlock = viewPointOfScene(block->sceneBoundingRect().center());
        const double laneSection = p.view->patternLaneCount() * laneH;
        const QPoint clipArea = viewPointOfScene(QPointF(24.25 * ppb, laneSection + 20.0));   // the audio track

        QCOMPARE(widgetAt(*p.view, emptyLane), p.gv->viewport());
        QCOMPARE(widgetAt(*p.view, onBlock), p.gv->viewport());
        QCOMPARE(widgetAt(*p.view, clipArea), p.gv->viewport());

        // Smart tool: clicks on an empty lane, a block and the clip area
        // select / deselect, and the ruler still seeks after each.
        clickAt(*p.view, emptyLane);
        TestHarness::pump(30);
        checkRulerSeek(p, 12.0, "after an empty-lane click");
        clickAt(*p.view, onBlock);
        TestHarness::pump(30);
        QVERIFY(p.gv->scene()->mouseGrabberItem() == nullptr);
        checkRulerSeek(p, 16.0, "after a block click");
        clickAt(*p.view, clipArea);
        TestHarness::pump(30);
        checkRulerSeek(p, 28.0, "after a clip-area click");

        // Range tool: a click (no drag) places the playhead, in the lanes and
        // in the clip area.
        p.view->setEditTool(EditTool::Range);
        clickAt(*p.view, emptyLane);
        TestHarness::pump(400);
        QCOMPARE(transportBeat(), 20.0);
        clickAt(*p.view, clipArea);
        TestHarness::pump(400);
        QCOMPARE(transportBeat(), 24.0);
        p.view->setEditTool(EditTool::Smart);
        checkRulerSeek(p, 6.0, "after Range-tool clicks");
    }

    // In Pattern mode Play loops the current pattern (live, the song
    // transport stays stopped), so the playlist playhead never moves. A click
    // on the playlist's ruler switches to Song mode, as in FL Studio.
    void rulerClickInPatternModeSwitchesToSong()
    {
        QVERIFY(setUpProject());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);
        pm().setMode(PatternManager::Mode::Pattern);

        PatternPlayer player(pm(), em());
        player.play(pattern_);
        TestHarness::pump(50);
        QVERIFY(player.isPlaying());
        QVERIFY(!harness().edit().getTransport().isPlaying());

        QSignalSpy modeSpy(&pm(), &PatternManager::modeChanged);
        checkRulerSeek(p, 14.0, "Pattern mode");
        QCOMPARE(pm().mode(), PatternManager::Mode::Song);
        QCOMPARE(int(modeSpy.count()), 1);
        player.stop();

        // Already in Song mode: nothing to switch.
        checkRulerSeek(p, 6.0, "Song mode");
        QCOMPARE(int(modeSpy.count()), 1);
    }

    void endOfSongStopsOnlyWhenPlaybackRunsAcrossIt()
    {
        QVERIFY(setUpProject());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);
        auto& transport = harness().edit().getTransport();
        auto& ts = harness().edit().tempoSequence;
        const double endBeat = ts.toBeats(tracktion::TimePosition() + harness().edit().getLength()).inBeats();
        QCOMPARE(endBeat, 12.0);

        // Playing up to the end: it stops there and rewinds...
        setTransportBeat(endBeat - 1.0);
        if (!startPlaying())
            QSKIP("the song transport does not play here (no audio device)");
        for (int i = 0; i < 60 && transport.isPlaying(); ++i) TestHarness::pump(50);
        QVERIFY(!transport.isPlaying());
        TestHarness::pump(300);
        QCOMPARE(transportBeat(), 0.0);
        // ...and the ruler moves it again afterwards.
        checkRulerSeek(p, 10.0, "after the end-of-song stop");

        // Played from past the end (a playhead left there, here by the
        // ruler): it plays on instead of jumping back to bar 1 at once.
        checkRulerSeek(p, endBeat + 12.0, "past the song end, stopped");
        transport.play(false);
        TestHarness::pump(600);
        QVERIFY2(transport.isPlaying(), qPrintable(QStringLiteral("stopped at beat %1").arg(transportBeat())));
        QVERIFY(transportBeat() > endBeat + 12.0);
        stopPlaying();

        // A ruler click past the end while playing: it plays on from there.
        setTransportBeat(2.0);
        QVERIFY(startPlaying());
        clickRuler(p, endBeat + 6.0, "past the end while playing");
        TestHarness::pump(500);
        QVERIFY2(transport.isPlaying(), qPrintable(QStringLiteral("stopped at beat %1").arg(transportBeat())));
        QVERIFY(transportBeat() >= endBeat + 6.0);
        stopPlaying();
        checkRulerSeek(p, 4.0, "after playing past the end");
    }

    // Seeks that cross the song end while playing are not the song ending,
    // however short: a scrub along the ruler at about playback speed, and a
    // click just past the end's grace period. Playback that was before the
    // end still stops once the end moves behind the playhead.
    void seeksAcrossTheEndWhilePlayingAreNotTheSongEnding()
    {
        QVERIFY(setUpProject());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);
        pm().setMode(PatternManager::Mode::Song);
        auto& transport = harness().edit().getTransport();
        auto& ts = harness().edit().tempoSequence;
        const double endSec = harness().edit().getLength().inSeconds();
        const double endBeat = ts.toBeats(tracktion::TimePosition::fromSeconds(endSec)).inBeats();
        QCOMPARE(endBeat, 12.0);
        const double beatsPerSecond = endBeat / endSec;   // one tempo
        auto beatAt = [&](double seconds) { return ts.toBeats(tracktion::TimePosition::fromSeconds(seconds)).inBeats(); };

        setTransportBeat(2.0);
        if (!startPlaying())
            QSKIP("the song transport does not play here (no audio device)");

        // A scrub across the end, one check's worth of playback per 50 ms.
        QWidget* w = widgetAt(*p.view, rulerPoint(p, endBeat - 1.0));
        QCOMPARE(w, static_cast<QWidget*>(p.ruler));
        auto at = [&](double beat) { return w->mapFrom(p.view.get(), rulerPoint(p, beat)); };
        sendMouse(w, QEvent::MouseButtonPress, at(endBeat - 1.0), Qt::LeftButton, Qt::LeftButton);
        const double step = beatsPerSecond * 0.05;
        for (double b = endBeat - 1.0; b <= endBeat + 3.0; b += step) {
            sendMouse(w, QEvent::MouseMove, at(b), Qt::NoButton, Qt::LeftButton);
            TestHarness::pump(50);
            QVERIFY2(transport.isPlaying(), qPrintable(QStringLiteral("stopped while scrubbing at beat %1 (transport at %2)")
                                                           .arg(b).arg(transportBeat())));
        }
        sendMouse(w, QEvent::MouseButtonRelease, at(endBeat + 3.0), Qt::LeftButton, Qt::NoButton);
        TestHarness::pump(400);
        QVERIFY2(transport.isPlaying(), qPrintable(QStringLiteral("stopped at beat %1 after the scrub").arg(transportBeat())));
        QVERIFY(transportBeat() > endBeat + 2.9);

        // Inside the end's 0.25 s grace period, then a click on the first
        // grid beat past it, 0.45 s further: within the old check's allowance
        // (a check's worth of playback + 0.5 s), which took it for playback.
        const double clickBeat = std::ceil(beatAt(endSec + 0.3));   // the snap grid is whole beats
        const double clickSec = ts.toTime(tracktion::BeatPosition::fromBeats(clickBeat)).inSeconds();
        const double preSec = clickSec - 0.45;
        QVERIFY(preSec < endSec + 0.25 && clickSec > endSec + 0.25);
        em().seek(tracktion::TimePosition::fromSeconds(preSec));
        TestHarness::pump(60);
        QVERIFY(transport.isPlaying());
        clickRuler(p, clickBeat, "just past the end while playing");
        TestHarness::pump(500);
        QVERIFY2(transport.isPlaying(), qPrintable(QStringLiteral("stopped at beat %1 after a short seek past the end")
                                                       .arg(transportBeat())));
        QVERIFY(transportBeat() >= clickBeat);
        stopPlaying();

        // The end moves behind the playhead while playing: it stops there.
        const int late = pm().placePattern(pattern_, 24.0, 2);
        QVERIFY(late > 0);
        setTransportBeat(18.0);
        QVERIFY(startPlaying());
        TestHarness::pump(200);
        QVERIFY(transport.isPlaying());
        QVERIFY(pm().removePlacement(late));
        QCOMPARE(ts.toBeats(tracktion::TimePosition() + harness().edit().getLength()).inBeats(), endBeat);
        for (int i = 0; i < 20 && transport.isPlaying(); ++i) TestHarness::pump(50);
        QVERIFY2(!transport.isPlaying(), "kept playing after the end moved behind the playhead");
        TestHarness::pump(300);
        QCOMPARE(transportBeat(), 0.0);
    }

    void rulerStaysLinedUpWithTheSceneAfterZoomAndScroll()
    {
        QVERIFY(setUpProject());
        auto p = makePlaylist();
        QVERIFY(p.ruler && p.gv && p.playheadLine);

        auto check = [&](const char* where) {
            const double beat = transportBeat();
            TestHarness::pump(50);
            QCOMPARE(p.ruler->scrollX(), double(p.gv->horizontalScrollBar()->value()));
            const int sceneX = p.gv->viewport()->mapTo(p.view.get(),
                                                       p.gv->mapFromScene(QPointF(p.playheadLine->line().x1(), 0))).x();
            const int rulerX = rulerPoint(p, beat).x();
            QVERIFY2(std::abs(sceneX - rulerX) <= 1,
                     qPrintable(QStringLiteral("%1: ruler playhead at x %2, scene playhead at x %3")
                                    .arg(where).arg(rulerX).arg(sceneX)));
        };
        auto visibleBeat = [&]() {
            return std::round((p.gv->horizontalScrollBar()->value() + 300.0) / p.view->pixelsPerBeat());
        };

        setTransportBeat(24.0);
        check("initial");
        p.view->setPixelsPerBeat(90.0);
        check("zoomed in");
        p.gv->horizontalScrollBar()->setValue(900);
        check("scrolled");
        checkRulerSeek(p, visibleBeat(), "zoomed and scrolled");
        p.view->zoomOut();
        p.view->zoomOut();
        check("zoomed out");
        checkRulerSeek(p, visibleBeat(), "zoomed out");
    }
};

OD_REGISTER_TEST(TestPlayheadSeek)
#include "tst_PlayheadSeek.moc"
