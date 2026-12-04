// Playlist lanes (FL-style playlist tracks): every pattern placement is one
// block on one lane (OpenDaw_playlistLane on all its clips). Default lane =
// the pattern's index; movePlacement moves every clip together (one undo
// step); duplicatePlacement / makePlacementUnique; lanes survive save/reload;
// clips without a lane (older projects) get the pattern-index lane; the
// place_pattern / move_pattern_placement / duplicate_pattern_placement tools;
// and the widget-free playlist logic (hidden channel tracks, one block per
// placement, lane count).

#include "TestHarness.h"

#include "ai/AiIds.h"
#include "engine/EditManager.h"
#include "engine/PatternManager.h"
#include "ui/timeline/ClipItem.h"
#include "ui/timeline/PatternBlockItem.h"
#include "ui/timeline/PatternLaneHeader.h"
#include "ui/timeline/PlaylistLanes.h"
#include "ui/timeline/TimelineView.h"
#include "ui/timeline/TrackHeaderWidget.h"

#include <QDir>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QApplication>
#include <QMouseEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>

using namespace OpenDaw;
using OpenDaw::Test::harness;
using OpenDaw::Test::TestHarness;

namespace {

const juce::Identifier kLaneProp("OpenDaw_playlistLane");
const juce::Identifier kPatternIdProp("OpenDaw_patternId");
const juce::Identifier kPlacementStartProp("OpenDaw_placementStart");

PatternManager& pm() { return harness().patternManager(); }
EditManager& em() { return harness().editManager(); }

QString dump(const QJsonObject& o)
{
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)).left(1500);
}

double clipStartBeat(te::Clip* clip)
{
    return harness().edit().tempoSequence.toBeats(clip->getPosition().getStart()).inBeats();
}

te::MidiClip* midiClip(te::EditItemID id)
{
    return dynamic_cast<te::MidiClip*>(te::findClipForID(harness().edit(), id));
}

std::optional<PatternPlacement> placementById(int placementId)
{
    for (const auto& pl : pm().placements(0))
        if (pl.placementId == placementId) return pl;
    return std::nullopt;
}

// The placement, or an empty one (placementId 0, lane -1) when missing, so a
// failed check reads as a mismatch instead of a crash.
PatternPlacement pl(int placementId)
{
    if (auto p = placementById(placementId)) return *p;
    PatternPlacement none;
    none.lane = -1;
    none.startBeat = -1.0;
    return none;
}

juce::File toJuce(const QString& path)
{
    return juce::File(juce::String::fromUTF8(QDir::toNativeSeparators(path).toUtf8().constData()));
}

void sendMouse(QWidget* w, QEvent::Type type, QPoint pos, Qt::MouseButton button, Qt::MouseButtons buttons,
               Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QMouseEvent ev(type, QPointF(pos), QPointF(w->mapToGlobal(pos)), button, buttons, mods);
    QApplication::sendEvent(w, &ev);
}

// A press, two moves and a release with the left button.
void dragLeft(QWidget* w, QPoint from, QPoint to, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    sendMouse(w, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, mods);
    sendMouse(w, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton, mods);
    sendMouse(w, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, mods);
    sendMouse(w, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, mods);
}

void doubleClickLeft(QWidget* w, QPoint at)
{
    sendMouse(w, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    sendMouse(w, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    sendMouse(w, QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton);
    sendMouse(w, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
}

QVector<PatternStep> row(const QString& pattern)
{
    QVector<PatternStep> steps(pattern.size());
    for (int i = 0; i < pattern.size(); ++i) steps[i].on = pattern[i] == QLatin1Char('x');
    return steps;
}

} // namespace

class TestPlaylistLanes : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    te::AudioTrack* kick_ = nullptr;
    te::AudioTrack* snare_ = nullptr;

    // Two channels ("Kick", "Snare") and a pattern using both. Returns its id.
    int setUpTwoChannelPattern(const QString& name = QStringLiteral("Beat"))
    {
        if (!kick_) {
            const QJsonObject k = harness().call("create_midi_track", QJsonObject{{"name", "Kick"}});
            kick_ = harness().trackById(TestHarness::findId(k, ids::kTrack));
            const QJsonObject s = harness().call("create_midi_track", QJsonObject{{"name", "Snare"}});
            snare_ = harness().trackById(TestHarness::findId(s, ids::kTrack));
        }
        if (!kick_ || !snare_) return 0;
        const int id = pm().createPattern(name);
        if (id <= 0) return 0;
        if (!pm().setChannelSteps(id, kick_->itemID, row("x...x...x...x...")))
            return 0;
        if (!pm().setChannelSteps(id, snare_->itemID, row("....x.......x...")))
            return 0;
        return id;
    }

private slots:
    void initTestCase() { QVERIFY(dir_.isValid()); }
    void init()
    {
        harness().resetProject();
        kick_ = snare_ = nullptr;
    }

    // ── Model ───────────────────────────────────────────────────────────────

    void defaultLaneIsPatternIndex()
    {
        const int a = setUpTwoChannelPattern("A");
        const int b = setUpTwoChannelPattern("B");
        QVERIFY(a > 0 && b > 0);
        QCOMPARE(pm().defaultLane(a), 0);
        QCOMPARE(pm().defaultLane(b), 1);
        QCOMPARE(pm().defaultLane(999), -1);

        const int pa = pm().placePattern(a, 0.0);
        const int pb = pm().placePattern(b, 0.0);
        QVERIFY(pa > 0 && pb > 0);
        QCOMPARE(pm().placementLane(pa), 0);
        QCOMPARE(pm().placementLane(pb), 1);
        QCOMPARE(pl(pa).lane, 0);
        QCOMPARE(pl(pb).lane, 1);

        // An explicit lane wins; every clip of the placement stores it.
        const int pc = pm().placePattern(a, 16.0, 6);
        QVERIFY(pc > 0);
        const auto pl = placementById(pc);
        QVERIFY(pl);
        QCOMPARE(pl->lane, 6);
        QCOMPARE(int(pl->clipIds.size()), 2);
        for (const auto& cid : pl->clipIds) {
            auto* mc = midiClip(cid);
            QVERIFY(mc);
            QCOMPARE(int(mc->state.getProperty(kLaneProp, -1)), 6);
        }
        QCOMPARE(pm().placementLane(12345), -1);
    }

    void moveMovesAllClipsAndUndoRestores()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const int pid = pm().placePattern(a, 0.0);
        QVERIFY(pid > 0);
        auto before = placementById(pid);
        QVERIFY(before);
        QCOMPARE(int(before->clipIds.size()), 2);

        auto& um = harness().edit().getUndoManager();
        um.beginNewTransaction();
        const int undoBefore = um.getUndoDescriptions().size();
        QVERIFY(pm().movePlacement(pid, 8.0, 3));
        QCOMPARE(um.getUndoDescriptions().size(), undoBefore + 1);

        auto moved = placementById(pid);
        QVERIFY(moved);
        QCOMPARE(moved->startBeat, 8.0);
        QCOMPARE(moved->lane, 3);
        QCOMPARE(pm().placementLane(pid), 3);
        QCOMPARE(int(moved->clipIds.size()), 2);
        for (const auto& cid : moved->clipIds) {
            auto* mc = midiClip(cid);
            QVERIFY(mc);
            QCOMPARE(clipStartBeat(mc), 8.0);
            QCOMPARE(double(mc->state.getProperty(kPlacementStartProp)), 8.0);
            QCOMPARE(int(mc->state.getProperty(kLaneProp)), 3);
            QCOMPARE(mc->getSequence().getNotes().isEmpty(), false);
        }

        // Moving only the lane keeps the start; a negative start clamps to 0.
        QVERIFY(pm().movePlacement(pid, 8.0, 1));
        QCOMPARE(pl(pid).startBeat, 8.0);
        QCOMPARE(pl(pid).lane, 1);
        QVERIFY(pm().movePlacement(pid, 8.0));   // lane -1: unchanged, nothing to do
        QCOMPARE(pl(pid).lane, 1);

        // Pattern edits regenerate the placement where it now is.
        QVERIFY(pm().setChannelSteps(a, kick_->itemID, row("x.x.x.x.x.x.x.x.")));
        TestHarness::pump(20);
        auto edited = placementById(pid);
        QVERIFY(edited);
        QCOMPARE(edited->startBeat, 8.0);
        QCOMPARE(edited->lane, 1);

        // Undo the edit and the lane move, then the first move: back at 0, lane 0.
        QVERIFY(um.undo());
        TestHarness::pump(20);
        QVERIFY(um.undo());
        TestHarness::pump(20);
        QCOMPARE(pl(pid).lane, 3);
        QVERIFY(um.undo());
        TestHarness::pump(20);
        auto restored = placementById(pid);
        QVERIFY(restored);
        QVERIFY(std::abs(restored->startBeat) < 1e-6);
        QCOMPARE(restored->lane, 0);
        for (const auto& cid : restored->clipIds)
            QVERIFY(std::abs(clipStartBeat(midiClip(cid))) < 1e-6);

        QVERIFY(!pm().movePlacement(98765, 4.0, 0));
    }

    void duplicateAndMakeUnique()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const int pid = pm().placePattern(a, 0.0, 2);
        QVERIFY(pid > 0);

        const int dup = pm().duplicatePlacement(pid, 16.0);
        QVERIFY(dup > 0 && dup != pid);
        QCOMPARE(pl(dup).patternId, a);
        QCOMPARE(pl(dup).startBeat, 16.0);
        QCOMPARE(pl(dup).lane, 2);   // the source's lane
        const int dup2 = pm().duplicatePlacement(pid, 32.0, 4);
        QVERIFY(dup2 > 0);
        QCOMPARE(pl(dup2).lane, 4);
        QCOMPARE(int(pm().placements(a).size()), 3);

        auto& um = harness().edit().getUndoManager();
        um.beginNewTransaction();
        const int undoBefore = um.getUndoDescriptions().size();
        const int patternsBefore = int(pm().patterns().size());
        const int unique = pm().makePlacementUnique(dup);
        QVERIFY(unique > 0 && unique != a);
        QCOMPARE(um.getUndoDescriptions().size(), undoBefore + 1);
        QCOMPARE(int(pm().patterns().size()), patternsBefore + 1);
        QCOMPARE(pl(dup).patternId, unique);
        QCOMPARE(pl(dup).lane, 2);
        QCOMPARE(pl(dup).startBeat, 16.0);
        QCOMPARE(int(pm().placements(a).size()), 2);
        for (const auto& cid : pl(dup).clipIds)
            QCOMPARE(int(midiClip(cid)->state.getProperty(kPatternIdProp)), unique);

        // Editing the original no longer changes the unique one.
        int notesBefore = 0;
        for (const auto& cid : pl(dup).clipIds)
            notesBefore += midiClip(cid)->getSequence().getNotes().size();
        QVERIFY(pm().setChannelSteps(a, kick_->itemID, row("xxxxxxxxxxxxxxxx")));
        TestHarness::pump(20);
        int notesAfter = 0;
        for (const auto& cid : pl(dup).clipIds)
            notesAfter += midiClip(cid)->getSequence().getNotes().size();
        QCOMPARE(notesAfter, notesBefore);

        // One undo (of the step edit, then of Make Unique) restores the link.
        QVERIFY(um.undo());
        TestHarness::pump(20);
        QVERIFY(um.undo());
        TestHarness::pump(20);
        QCOMPARE(int(pm().patterns().size()), patternsBefore);
        QCOMPARE(pl(dup).patternId, a);
        QCOMPARE(int(pm().placements(a).size()), 3);
    }

    void lanePersistsAcrossSaveReload()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const int pid = pm().placePattern(a, 4.0, 4);
        QVERIFY(pid > 0);
        const int other = pm().placePattern(a, 12.0);
        QVERIFY(other > 0);

        const QString path = QDir(dir_.path()).filePath("lanes.tracktionedit");
        QVERIFY(em().saveEditAs(toJuce(path)));
        harness().resetProject();
        kick_ = snare_ = nullptr;
        QVERIFY(pm().placements(0).isEmpty());
        QVERIFY(em().loadEdit(toJuce(path)));
        TestHarness::pump(50);

        const auto list = pm().placements(0);
        QCOMPARE(int(list.size()), 2);
        QCOMPARE(list[0].startBeat, 4.0);
        QCOMPARE(list[0].lane, 4);
        QCOMPARE(list[1].startBeat, 12.0);
        QCOMPARE(list[1].lane, 0);
    }

    void legacyClipsGetPatternIndexLane()
    {
        const int a = setUpTwoChannelPattern("A");
        const int b = setUpTwoChannelPattern("B");
        QVERIFY(a > 0 && b > 0);
        const int pb = pm().placePattern(b, 0.0, 5);
        QVERIFY(pb > 0);
        QCOMPARE(pm().placementLane(pb), 5);

        // An older project: no lane stored on the clips.
        for (const auto& cid : pl(pb).clipIds)
            midiClip(cid)->state.removeProperty(kLaneProp, nullptr);
        QCOMPARE(pm().placementLane(pb), 1);   // B is the second pattern
        QCOMPARE(pl(pb).lane, 1);

        // Cloning A shifts B's index, deleting A shifts it back: either way
        // the placement stays on the lane it is shown on (the lane is
        // written onto its clips first, in the same undo step).
        auto& um = harness().edit().getUndoManager();
        um.beginNewTransaction();
        const int aCopy = pm().clonePattern(a);   // inserted right after A
        QVERIFY(aCopy > 0);
        QCOMPARE(pm().defaultLane(b), 2);
        QCOMPARE(pm().placementLane(pb), 1);
        for (const auto& cid : pl(pb).clipIds)
            QCOMPARE(int(midiClip(cid)->state.getProperty(kLaneProp, -1)), 1);
        QVERIFY(um.undo());   // the clone and the lanes it wrote
        TestHarness::pump(20);
        QVERIFY(!pm().patternExists(aCopy));
        for (const auto& cid : pl(pb).clipIds)
            QVERIFY(!midiClip(cid)->state.hasProperty(kLaneProp));
        QCOMPARE(pm().placementLane(pb), 1);
        um.beginNewTransaction();
        QVERIFY(pm().removePattern(a));
        QCOMPARE(pm().defaultLane(b), 0);
        QCOMPARE(pm().placementLane(pb), 1);

        // Editing it writes the lane it is on, which then sticks.
        QVERIFY(pm().setChannelSteps(b, kick_->itemID, row("x.......x.......")));
        for (const auto& cid : pl(pb).clipIds)
            QCOMPARE(int(midiClip(cid)->state.getProperty(kLaneProp, -1)), 1);
    }

    // ── Agent tools ─────────────────────────────────────────────────────────

    void toolsPlaceMoveDuplicateWithLanes()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const QString pattern = ids::makePattern(a);

        OD_CALL_OK(placed, "place_pattern", (QJsonObject{{"pattern", pattern}, {"start_bar", 1}, {"lane", 2}}));
        QCOMPARE(placed.value("lane").toInt(-1), 2);
        const int pid = placed.value("placement_id").toInt();
        QVERIFY(pid > 0);

        OD_CALL_OK(dflt, "place_pattern", (QJsonObject{{"pattern", pattern}}));
        QCOMPARE(dflt.value("lane").toInt(-1), 0);   // the pattern's index

        OD_CALL_OK(moved, "move_pattern_placement",
                   (QJsonObject{{"placement_id", pid}, {"start_bar", 3}, {"lane", 5}}));
        QCOMPARE(moved.value("lane").toInt(-1), 5);
        QCOMPARE(moved.value("start_beat").toDouble(), 8.0);
        QCOMPARE(pm().placementLane(pid), 5);

        // Lane only.
        OD_CALL_OK(laneOnly, "move_pattern_placement", (QJsonObject{{"placement_id", pid}, {"lane", 1}}));
        QCOMPARE(laneOnly.value("lane").toInt(-1), 1);
        QCOMPARE(laneOnly.value("start_beat").toDouble(), 8.0);

        // get_pattern and list_patterns report the lanes.
        OD_CALL_OK(got, "get_pattern", (QJsonObject{{"pattern", pattern}}));
        QSet<int> lanes;
        for (const auto& v : got.value("placements").toArray()) lanes.insert(v.toObject().value("lane").toInt(-1));
        QCOMPARE(lanes, (QSet<int>{0, 1}));
        OD_CALL_OK(listed, "list_patterns", QJsonObject{});
        bool sawLane = false;
        for (const auto& p : listed.value("patterns").toArray())
            for (const auto& v : p.toObject().value("placements").toArray())
                if (v.toObject().value("placement_id").toInt() == pid)
                    sawLane = v.toObject().value("lane").toInt(-1) == 1;
        QVERIFY2(sawLane, qPrintable(dump(listed)));

        // A copy goes right after its source, on the source's lane.
        OD_CALL_OK(copy, "duplicate_pattern_placement", (QJsonObject{{"placement_id", pid}}));
        QCOMPARE(copy.value("start_beat").toDouble(), 12.0);
        QCOMPARE(copy.value("lane").toInt(-1), 1);
        QVERIFY(copy.value("placement_id").toInt() != pid);
        OD_CALL_OK(copy2, "duplicate_pattern_placement",
                   (QJsonObject{{"placement_id", pid}, {"start_beat", 32}, {"lane", 7}}));
        QCOMPARE(copy2.value("lane").toInt(-1), 7);
        QCOMPARE(int(pm().placements(a).size()), 4);

        // Errors.
        harness().call("move_pattern_placement", QJsonObject{{"placement_id", pid}});
        QVERIFY(harness().lastCallFailed());
        harness().call("move_pattern_placement", QJsonObject{{"placement_id", pid}, {"lane", -1}});
        QVERIFY(harness().lastCallFailed());
        harness().call("move_pattern_placement", QJsonObject{{"placement_id", 9999}, {"lane", 0}});
        QVERIFY(harness().lastCallFailed());
        harness().call("place_pattern", QJsonObject{{"pattern", pattern}, {"lane", 2.5}});
        QVERIFY(harness().lastCallFailed());

        // One undo step per call.
        OD_CALL_OK(undone, "undo", QJsonObject{});
        QCOMPARE(int(pm().placements(a).size()), 3);
    }

    // ── Playlist presentation (widget-free) ─────────────────────────────────

    void hiddenChannelTracksAndOneBlockPerPlacement()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const QJsonObject e = harness().call("create_midi_track", QJsonObject{{"name", "Empty"}});
        auto* empty = harness().trackById(TestHarness::findId(e, ids::kTrack));
        QVERIFY(empty);
        const int p1 = pm().placePattern(a, 0.0);
        const int p2 = pm().placePattern(a, 4.0, 3);
        QVERIFY(p1 > 0 && p2 > 0);

        const auto all = em().getDisplayItems();
        auto shownTracks = [&](bool showChannels) {
            QSet<te::AudioTrack*> out;
            for (const auto& item : playlist::shownDisplayItems(em(), &pm(), showChannels, all))
                if (item.type == EditManager::DisplayItem::Track) out.insert(item.track);
            return out;
        };
        QSet<te::AudioTrack*> everyTrack;
        for (const auto& item : all)
            if (item.type == EditManager::DisplayItem::Track) everyTrack.insert(item.track);

        // Channels with only pattern clips (or none) are hidden; the rest stay.
        auto hidden = shownTracks(false);
        QVERIFY(!hidden.contains(kick_));
        QVERIFY(!hidden.contains(snare_));
        QVERIFY(!hidden.contains(empty));
        for (auto* t : everyTrack)
            QCOMPARE(hidden.contains(t), !playlist::isPatternOnlyChannel(em(), pm(), t));
        // Audio tracks always stay.
        auto* audio = em().addAudioTrack();
        QVERIFY(audio);
        QVERIFY(!playlist::isPatternOnlyChannel(em(), pm(), audio));
        // "Show channel tracks" and no pattern manager show everything.
        QCOMPARE(shownTracks(true), everyTrack);
        QCOMPARE(int(playlist::shownDisplayItems(em(), nullptr, false, all).size()), int(all.size()));

        // An ordinary clip on a channel brings its track back.
        QVERIFY(em().addMidiClipToTrack(*kick_, 32.0, 4.0));
        const auto withClip = playlist::shownDisplayItems(em(), &pm(), false, em().getDisplayItems());
        bool kickShown = false;
        for (const auto& item : withClip) kickShown = kickShown || item.track == kick_;
        QVERIFY(kickShown);

        // One block per placement (each is two clips), on its lane.
        const auto blocks = playlist::patternBlocks(pm());
        QCOMPARE(int(blocks.size()), 2);
        QCOMPARE(blocks[0].placementId, p1);
        QCOMPARE(blocks[0].lane, 0);
        QCOMPARE(blocks[0].lengthBeats, 4.0);
        QCOMPARE(blocks[0].name, QStringLiteral("Beat"));
        QCOMPARE(blocks[1].placementId, p2);
        QCOMPARE(blocks[1].lane, 3);
        QCOMPARE(blocks[1].startBeat, 4.0);
        // Lanes shown: up to the last used one, plus an empty one.
        QCOMPARE(playlist::laneCount(blocks), 5);
        QCOMPARE(playlist::laneCount({}), 1);

        // The preview key follows the notes.
        const QString key = playlist::patternPreviewKey(*pm().pattern(a));
        QVERIFY(pm().setChannelSteps(a, snare_->itemID, row("x...............")));
        QVERIFY(playlist::patternPreviewKey(*pm().pattern(a)) != key);
    }

    // ── The playlist widget, offscreen ──────────────────────────────────────

    void timelineDrawsBlocksAndHidesChannelTracks()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const int p1 = pm().placePattern(a, 0.0);
        const int p2 = pm().placePattern(a, 8.0, 2);
        QVERIFY(p1 > 0 && p2 > 0);
        QSettings().setValue(QString::fromLatin1(playlist::kShowChannelTracksKey), false);

        TimelineView view(&em());
        view.resize(1200, 800);
        view.setPatternManager(&pm());
        view.show();
        TestHarness::pump(50);

        auto* gv = view.findChild<QGraphicsView*>();
        QVERIFY(gv && gv->scene());
        auto blocks = [&]() {
            QList<PatternBlockItem*> out;
            for (auto* item : gv->scene()->items())
                if (item->type() == PatternBlockItem::Type) out << static_cast<PatternBlockItem*>(item);
            return out;
        };
        auto patternClipItems = [&]() {
            int n = 0;
            for (auto* item : gv->scene()->items())
                if (item->type() == ClipItem::Type)
                    if (pm().patternOfClip(static_cast<ClipItem*>(item)->clip()) > 0) ++n;
            return n;
        };
        auto headerShown = [&](te::AudioTrack* t) {
            for (auto* h : view.findChildren<TrackHeaderWidget*>())
                if (!h->isHidden() && h->trackAlive() && h->track() == t) return true;
            return false;
        };

        // One block per placement (each made of two clips), on its lane;
        // the channel tracks and their clips are not shown.
        QCOMPARE(int(blocks().size()), 2);
        QCOMPARE(patternClipItems(), 0);
        QVERIFY(!headerShown(kick_));
        QVERIFY(!headerShown(snare_));
        QCOMPARE(view.patternLaneCount(), 4);   // lanes 0..2 + one empty

        // The lanes' header sits above the first track header, lined up
        // with the scene rows (1px gap like every header).
        auto* laneHeader = view.findChild<PatternLaneHeader*>();
        QVERIFY(laneHeader && !laneHeader->isHidden());
        QCOMPARE(laneHeader->laneCount(), 4);
        int firstTrackTop = -1;
        for (auto* h : view.findChildren<TrackHeaderWidget*>())
            if (!h->isHidden() && (firstTrackTop < 0 || h->geometry().top() < firstTrackTop))
                firstTrackTop = h->geometry().top();
        if (firstTrackTop >= 0)
            QCOMPARE(firstTrackTop, laneHeader->geometry().bottom() + 2);

        // Block geometry follows the placement.
        double laneTopOf2 = -1.0;
        for (auto* b : blocks())
            if (b->placementId() == p2) {
                QCOMPARE(b->pos().x(), 8.0 * view.pixelsPerBeat());
                laneTopOf2 = b->pos().y() - 1.0;
            }
        QVERIFY(laneTopOf2 > 0.0);

        // "Show channel tracks": the channels and their pattern clips are back.
        view.setShowChannelTracks(true);
        TestHarness::pump(50);
        QVERIFY(headerShown(kick_));
        QVERIFY(headerShown(snare_));
        QCOMPARE(patternClipItems(), 4);
        QCOMPARE(int(blocks().size()), 2);
        view.setShowChannelTracks(false);
        TestHarness::pump(50);
        QVERIFY(!headerShown(kick_));
        QCOMPARE(patternClipItems(), 0);

        // A model move redraws the block where it now is.
        QVERIFY(pm().movePlacement(p1, 16.0, 1));
        TestHarness::pump(50);
        bool found = false;
        for (auto* b : blocks())
            if (b->placementId() == p1) {
                found = true;
                QCOMPARE(b->pos().x(), 16.0 * view.pixelsPerBeat());
                QCOMPARE(b->block().lane, 1);
            }
        QVERIFY(found);

        // An ordinary clip on a channel brings its track back.
        QVERIFY(em().addMidiClipToTrack(*kick_, 40.0, 4.0));
        TestHarness::pump(50);
        QVERIFY(headerShown(kick_));
        QVERIFY(!headerShown(snare_));
        // ...with only that clip drawn on it: its pattern clips stay blocks.
        QCOMPARE(patternClipItems(), 0);
        int ordinary = 0;
        for (auto* item : gv->scene()->items())
            if (item->type() == ClipItem::Type) ++ordinary;
        QCOMPARE(ordinary, 1);

        // Selected blocks go with Delete (one undo step).
        for (auto* b : blocks()) b->setSelected(b->placementId() == p2);
        QCOMPARE(view.selectedPlacements(), QVector<int>{ p2 });
        view.deleteSelection(false);
        TestHarness::pump(50);
        QCOMPARE(int(pm().placements(a).size()), 1);
        QCOMPARE(int(blocks().size()), 1);
        QVERIFY(harness().edit().getUndoManager().undo());
        TestHarness::pump(50);
        QCOMPARE(int(pm().placements(a).size()), 2);
        QCOMPARE(int(blocks().size()), 2);
    }

    void timelineBlockMouseEditing()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        const int p1 = pm().placePattern(a, 0.0);
        QVERIFY(p1 > 0);
        QSettings().setValue(QString::fromLatin1(playlist::kShowChannelTracksKey), false);

        TimelineView view(&em());
        view.resize(1400, 800);
        view.setPatternManager(&pm());
        view.setEditTool(EditTool::Smart);
        view.snapper().setMode(SnapMode::Beat);
        view.show();
        TestHarness::pump(50);

        auto* gv = view.findChild<QGraphicsView*>();
        QVERIFY(gv && gv->scene());
        auto block = [&](int placementId) -> PatternBlockItem* {
            for (auto* item : gv->scene()->items())
                if (item->type() == PatternBlockItem::Type
                    && static_cast<PatternBlockItem*>(item)->placementId() == placementId)
                    return static_cast<PatternBlockItem*>(item);
            return nullptr;
        };
        auto* b = block(p1);
        QVERIFY(b);
        const double ppb = view.pixelsPerBeat();
        const double laneH = b->rect().height() + 2.0;
        const QPointF centre = b->sceneBoundingRect().center();

        // Drag: 8 beats right and one lane down, applied on release.
        dragLeft(gv->viewport(), gv->mapFromScene(centre), gv->mapFromScene(centre + QPointF(8.0 * ppb, laneH)));
        TestHarness::pump(50);
        QCOMPARE(pl(p1).startBeat, 8.0);
        QCOMPARE(pl(p1).lane, 1);
        QCOMPARE(int(pm().placements(a).size()), 1);

        // Ctrl+drag: a copy 8 beats later on the same lane; the source stays.
        b = block(p1);
        QVERIFY(b);
        const QPointF centre2 = b->sceneBoundingRect().center();
        dragLeft(gv->viewport(), gv->mapFromScene(centre2), gv->mapFromScene(centre2 + QPointF(8.0 * ppb, 0.0)),
                 Qt::ControlModifier);
        TestHarness::pump(50);
        const auto list = pm().placements(a);
        QCOMPARE(int(list.size()), 2);
        QCOMPARE(pl(p1).startBeat, 8.0);
        bool copyFound = false;
        for (const auto& p : list)
            if (p.placementId != p1) copyFound = std::abs(p.startBeat - 16.0) < 1e-6 && p.lane == 1;
        QVERIFY(copyFound);

        // Double-click a block: the pattern becomes current and opens.
        const int other = pm().createPattern("Other");
        QVERIFY(other > 0);
        pm().setCurrentPattern(other);
        QSignalSpy opened(&view, &TimelineView::patternOpenRequested);
        b = block(p1);
        QVERIFY(b);
        doubleClickLeft(gv->viewport(), gv->mapFromScene(b->sceneBoundingRect().center()));
        TestHarness::pump(50);
        QCOMPARE(int(opened.count()), 1);
        QCOMPARE(opened.first().first().toInt(), a);
        QCOMPARE(pm().currentPattern(), a);

        // Double-click an empty lane: the current pattern lands there, at the
        // start of the bar clicked.
        const QPointF emptySpot((32.0 + 1.5) * ppb, 0.5 * laneH);   // lane 0, beat 33.5
        doubleClickLeft(gv->viewport(), gv->mapFromScene(emptySpot));
        TestHarness::pump(50);
        bool placedThere = false;
        for (const auto& p : pm().placements(a))
            if (std::abs(p.startBeat - 32.0) < 1e-6 && p.lane == 0) placedThere = true;
        QVERIFY(placedThere);
        QCOMPARE(int(pm().placements(a).size()), 3);

        // Eraser removes a block.
        view.setEditTool(EditTool::Eraser);
        b = block(p1);
        QVERIFY(b);
        const QPoint at = gv->mapFromScene(b->sceneBoundingRect().center());
        sendMouse(gv->viewport(), QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        sendMouse(gv->viewport(), QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
        TestHarness::pump(50);
        QCOMPARE(int(pm().placements(a).size()), 2);
        QVERIFY(!block(p1));
        view.setEditTool(EditTool::Smart);

        // Dragging one of several selected blocks moves them all by the same
        // offset, in one undo step.
        auto before = pm().placements(a);
        QCOMPARE(int(before.size()), 2);
        for (auto* item : gv->scene()->items())
            if (item->type() == PatternBlockItem::Type) item->setSelected(true);
        auto* first = block(before[0].placementId);
        QVERIFY(first && first->isSelected());
        auto& um = harness().edit().getUndoManager();
        um.beginNewTransaction();
        const int undoBefore = um.getUndoDescriptions().size();
        const QPointF c3 = first->sceneBoundingRect().center();
        dragLeft(gv->viewport(), gv->mapFromScene(c3), gv->mapFromScene(c3 + QPointF(4.0 * ppb, 0.0)));
        TestHarness::pump(50);
        QCOMPARE(um.getUndoDescriptions().size(), undoBefore + 1);
        for (const auto& b0 : before) {
            QCOMPARE(pl(b0.placementId).startBeat, b0.startBeat + 4.0);
            QCOMPARE(pl(b0.placementId).lane, b0.lane);
        }
        QCOMPARE(view.selectedPlacements().size(), 2);
        QVERIFY(um.undo());
        TestHarness::pump(50);
        for (const auto& b0 : before)
            QCOMPARE(pl(b0.placementId).startBeat, b0.startBeat);
    }

    void longPatternPreviewStaysSmall()
    {
        const int a = setUpTwoChannelPattern();
        QVERIFY(a > 0);
        QVERIFY(pm().setPatternLength(a, 256));   // 64 beats: 12800 px at 200 px/beat
        const int p1 = pm().placePattern(a, 0.0);
        QVERIFY(p1 > 0);
        TimelineView view(&em());
        view.resize(1000, 600);
        view.setPatternManager(&pm());
        view.setPixelsPerBeat(200.0);
        view.show();
        TestHarness::pump(50);
        auto* gv = view.findChild<QGraphicsView*>();
        QVERIFY(gv && gv->scene());
        PatternBlockItem* b = nullptr;
        for (auto* item : gv->scene()->items())
            if (item->type() == PatternBlockItem::Type) b = static_cast<PatternBlockItem*>(item);
        QVERIFY(b);
        QCOMPARE(b->rect().width(), 64.0 * 200.0);
        // Paints (the preview is rendered at most 4096 px wide and stretched).
        QVERIFY(!gv->viewport()->grab().isNull());
    }
};

OD_REGISTER_TEST(TestPlaylistLanes)
#include "tst_PlaylistLanes.moc"
