// Playlist lane settings (FL-style playlist track headers): every lane has a
// name, a colour, mute and solo, stored in the Edit (OpenDaw_PLAYLIST_LANES)
// through the UndoManager. Defaults; persistence; one undo step each; mute
// and solo are audible (the placement clips are muted) and stay applied when
// the pattern is regenerated or a block moves onto/off the lane; insert, move
// and delete lanes; the set_playlist_lane / list_playlist_lanes tools; and
// the header widget (name, colour, mute LED, in-place rename).

#include "TestHarness.h"

#include "ai/AiIds.h"
#include "engine/EditManager.h"
#include "engine/PatternManager.h"
#include "ui/timeline/PatternBlockItem.h"
#include "ui/timeline/PatternLaneHeader.h"
#include "ui/timeline/PlaylistLanes.h"
#include "ui/timeline/TimelineView.h"

#include <QDir>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace OpenDaw;
using OpenDaw::Test::harness;
using OpenDaw::Test::TestHarness;

namespace {

PatternManager& pm() { return harness().patternManager(); }
EditManager& em() { return harness().editManager(); }
juce::UndoManager& um() { return harness().edit().getUndoManager(); }

QString dump(const QJsonObject& o)
{
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)).left(1500);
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

QVector<te::EditItemID> clipIdsOf(int placementId)
{
    auto p = placementById(placementId);
    return p ? p->clipIds : QVector<te::EditItemID>();
}

int laneOf(int placementId)
{
    auto p = placementById(placementId);
    return p ? p->lane : -1;
}

// 1 = every clip of the placement muted, 0 = none, -1 = mixed or no clips.
int muteState(int placementId)
{
    auto p = placementById(placementId);
    if (!p || p->clipIds.isEmpty()) return -1;
    int muted = 0;
    for (const auto& id : p->clipIds) {
        auto* mc = midiClip(id);
        if (!mc) return -1;
        if (mc->isMuted()) ++muted;
    }
    if (muted == 0) return 0;
    return muted == p->clipIds.size() ? 1 : -1;
}

juce::File toJuce(const QString& path)
{
    return juce::File(juce::String::fromUTF8(QDir::toNativeSeparators(path).toUtf8().constData()));
}

QVector<PatternStep> row(const QString& pattern)
{
    QVector<PatternStep> steps(pattern.size());
    for (int i = 0; i < pattern.size(); ++i) steps[i].on = pattern[i] == QLatin1Char('x');
    return steps;
}

// One undo step: the number of undo descriptions grows by exactly one.
struct UndoCounter {
    int before = 0;
    UndoCounter() { um().beginNewTransaction(); before = um().getUndoDescriptions().size(); }
    int added() const { return um().getUndoDescriptions().size() - before; }
};

} // namespace

class TestPlaylistLaneSettings : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    te::AudioTrack* kick_ = nullptr;
    te::AudioTrack* snare_ = nullptr;
    te::AudioTrack* hat_ = nullptr;

    int setUpPattern(const QString& name = QStringLiteral("Beat"))
    {
        if (!kick_) {
            const QJsonObject k = harness().call("create_midi_track", QJsonObject{{"name", "Kick"}});
            kick_ = harness().trackById(TestHarness::findId(k, ids::kTrack));
            const QJsonObject s = harness().call("create_midi_track", QJsonObject{{"name", "Snare"}});
            snare_ = harness().trackById(TestHarness::findId(s, ids::kTrack));
            const QJsonObject h = harness().call("create_midi_track", QJsonObject{{"name", "Hat"}});
            hat_ = harness().trackById(TestHarness::findId(h, ids::kTrack));
        }
        if (!kick_ || !snare_ || !hat_) return 0;
        const int id = pm().createPattern(name);
        if (id <= 0) return 0;
        if (!pm().setChannelSteps(id, kick_->itemID, row("x...x...x...x..."))) return 0;
        if (!pm().setChannelSteps(id, snare_->itemID, row("....x.......x..."))) return 0;
        return id;
    }

private slots:
    void initTestCase() { QVERIFY(dir_.isValid()); }
    void init()
    {
        harness().resetProject();
        kick_ = snare_ = hat_ = nullptr;
    }

    // ── Model ───────────────────────────────────────────────────────────────

    void defaultsAndEachSettingIsOneUndoStep()
    {
        QCOMPARE(pm().usedPlaylistLaneCount(), 0);
        auto l = pm().playlistLane(3);
        QCOMPARE(l.lane, 3);
        QCOMPARE(l.name, QStringLiteral("Playlist 4"));
        QVERIFY(!l.customName);
        QVERIFY(!l.colour.isValid());
        QVERIFY(!l.muted && !l.solo && !l.effectivelyMuted);
        QCOMPARE(int(pm().playlistLanes(3).size()), 3);
        QCOMPARE(pm().playlistLanes(3)[2].name, QStringLiteral("Playlist 3"));

        {
            UndoCounter u;
            QVERIFY(pm().setPlaylistLaneName(2, "  Drums "));
            QCOMPARE(u.added(), 1);
        }
        QCOMPARE(pm().playlistLane(2).name, QStringLiteral("Drums"));
        QVERIFY(pm().playlistLane(2).customName);
        QCOMPARE(pm().usedPlaylistLaneCount(), 3);   // a lane with settings counts as used
        {
            UndoCounter u;
            QVERIFY(pm().setPlaylistLaneColour(2, QColor("#ff8800")));
            QCOMPARE(u.added(), 1);
        }
        QCOMPARE(pm().playlistLane(2).colour, QColor("#ff8800"));
        {
            UndoCounter u;
            QVERIFY(pm().setPlaylistLaneMuted(2, true));
            QCOMPARE(u.added(), 1);
        }
        QVERIFY(pm().playlistLane(2).muted && pm().playlistLane(2).effectivelyMuted);
        {
            UndoCounter u;
            QVERIFY(pm().setPlaylistLaneSolo(1, true));
            QCOMPARE(u.added(), 1);
        }
        QVERIFY(pm().playlistLane(1).solo);
        QVERIFY(pm().anyPlaylistLaneSoloed());
        QVERIFY(pm().playlistLane(0).effectivelyMuted);   // not soloed while lane 1 is
        QVERIFY(!pm().playlistLane(1).effectivelyMuted);

        // Writing the current value adds no undo step.
        {
            UndoCounter u;
            QVERIFY(pm().setPlaylistLaneMuted(2, true));
            QVERIFY(pm().setPlaylistLaneName(2, "Drums"));
            QCOMPARE(u.added(), 0);
        }

        // Undo, one setting at a time, back to the defaults.
        QVERIFY(um().undo());
        TestHarness::pump(20);
        QVERIFY(!pm().anyPlaylistLaneSoloed());
        QVERIFY(um().undo());
        QVERIFY(!pm().playlistLane(2).muted);
        QVERIFY(um().undo());
        QVERIFY(!pm().playlistLane(2).colour.isValid());
        QVERIFY(um().undo());
        QCOMPARE(pm().playlistLane(2).name, QStringLiteral("Playlist 3"));
        QCOMPARE(pm().usedPlaylistLaneCount(), 0);
        QVERIFY(um().redo());
        QCOMPARE(pm().playlistLane(2).name, QStringLiteral("Drums"));

        // Reset: name and colour back to default; the default name or "" resets too.
        QVERIFY(pm().setPlaylistLaneColour(2, QColor(Qt::red)));
        QVERIFY(pm().resetPlaylistLane(2));
        QVERIFY(!pm().playlistLane(2).customName);
        QVERIFY(!pm().playlistLane(2).colour.isValid());
        QVERIFY(pm().setPlaylistLaneName(0, "X"));
        QVERIFY(pm().setPlaylistLaneName(0, "Playlist 1"));
        QVERIFY(!pm().playlistLane(0).customName);

        // Out of range.
        QVERIFY(!pm().setPlaylistLaneName(-1, "A"));
        QVERIFY(!pm().setPlaylistLaneMuted(PatternManager::kMaxPlaylistLane + 1, true));
    }

    void settingsPersistAcrossSaveReload()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p = pm().placePattern(a, 0.0, 1);
        QVERIFY(p > 0);
        QVERIFY(pm().setPlaylistLaneName(1, "Bass"));
        QVERIFY(pm().setPlaylistLaneColour(1, QColor("#3366cc")));
        QVERIFY(pm().setPlaylistLaneMuted(1, true));
        QVERIFY(pm().setPlaylistLaneSolo(4, true));
        QCOMPARE(muteState(p), 1);

        const QString path = QDir(dir_.path()).filePath("lanesettings.tracktionedit");
        QVERIFY(em().saveEditAs(toJuce(path)));
        harness().resetProject();
        kick_ = snare_ = hat_ = nullptr;
        QVERIFY(!pm().playlistLane(1).customName);
        QVERIFY(em().loadEdit(toJuce(path)));
        TestHarness::pump(50);

        const auto l1 = pm().playlistLane(1);
        QCOMPARE(l1.name, QStringLiteral("Bass"));
        QCOMPARE(l1.colour, QColor("#3366cc"));
        QVERIFY(l1.muted);
        QVERIFY(pm().playlistLane(4).solo);
        QCOMPARE(pm().usedPlaylistLaneCount(), 5);
        const auto list = pm().placements(0);
        QCOMPARE(int(list.size()), 1);
        QCOMPARE(muteState(list[0].placementId), 1);
    }

    // ── Mute and solo are audible ───────────────────────────────────────────

    void muteMutesClipsAndSurvivesRegenerationAndMoves()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        const int p1 = pm().placePattern(a, 4.0, 1);
        QVERIFY(p0 > 0 && p1 > 0);
        QCOMPARE(muteState(p0), 0);
        QCOMPARE(muteState(p1), 0);

        {
            UndoCounter u;
            QVERIFY(pm().setPlaylistLaneMuted(0, true));
            QCOMPARE(u.added(), 1);   // the setting and the clip mutes together
        }
        QCOMPARE(muteState(p0), 1);
        QCOMPARE(muteState(p1), 0);

        // The pattern changes: its clips are regenerated, a new channel adds
        // a clip; lane 0's stay muted, lane 1's stay unmuted.
        QVERIFY(pm().setChannelSteps(a, kick_->itemID, row("x.x.x.x.x.x.x.x.")));
        QVERIFY(pm().setChannelSteps(a, hat_->itemID, row("xxxxxxxxxxxxxxxx")));
        TestHarness::pump(20);
        QCOMPARE(int(placementById(p0)->clipIds.size()), 3);
        QCOMPARE(muteState(p0), 1);
        QCOMPARE(muteState(p1), 0);
        QVERIFY(pm().setPatternLength(a, 32));
        QCOMPARE(muteState(p0), 1);

        // A new placement on the muted lane is muted; moving a block onto it
        // mutes it, moving it off unmutes it.
        const int p2 = pm().placePattern(a, 16.0, 0);
        QVERIFY(p2 > 0);
        QCOMPARE(muteState(p2), 1);
        QVERIFY(pm().movePlacement(p1, 32.0, 0));
        QCOMPARE(muteState(p1), 1);
        QVERIFY(pm().movePlacement(p1, 32.0, 2));
        QCOMPARE(muteState(p1), 0);
        const int dup = pm().duplicatePlacement(p1, 48.0, 0);
        QVERIFY(dup > 0);
        QCOMPARE(muteState(dup), 1);

        // Unmute: everything on the lane plays again.
        QVERIFY(pm().setPlaylistLaneMuted(0, false));
        QCOMPARE(muteState(p0), 0);
        QCOMPARE(muteState(p2), 0);
        QCOMPARE(muteState(dup), 0);
        // ...and undo mutes them again.
        QVERIFY(um().undo());
        TestHarness::pump(20);
        QVERIFY(pm().playlistLane(0).muted);
        QCOMPARE(muteState(p0), 1);
        QCOMPARE(muteState(dup), 1);

        // The block shows it.
        bool sawMutedBlock = false;
        for (const auto& b : playlist::patternBlocks(pm())) {
            QCOMPARE(b.muted, b.lane == 0);
            sawMutedBlock = sawMutedBlock || b.muted;
        }
        QVERIFY(sawMutedBlock);
    }

    void soloLogic()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        const int p1 = pm().placePattern(a, 0.0, 1);
        const int p2 = pm().placePattern(a, 0.0, 2);
        QVERIFY(p0 > 0 && p1 > 0 && p2 > 0);

        QVERIFY(pm().setPlaylistLaneSolo(1, true));
        QCOMPARE(muteState(p0), 1);
        QCOMPARE(muteState(p1), 0);
        QCOMPARE(muteState(p2), 1);
        // Two soloed lanes play.
        QVERIFY(pm().setPlaylistLaneSolo(2, true));
        QCOMPARE(muteState(p0), 1);
        QCOMPARE(muteState(p1), 0);
        QCOMPARE(muteState(p2), 0);
        // Mute wins over solo.
        QVERIFY(pm().setPlaylistLaneMuted(2, true));
        QCOMPARE(muteState(p2), 1);
        QVERIFY(pm().playlistLane(2).effectivelyMuted);
        // A block moved onto a lane that is not soloed goes silent.
        QVERIFY(pm().movePlacement(p1, 0.0, 3));
        QCOMPARE(muteState(p1), 1);
        QVERIFY(pm().movePlacement(p1, 0.0, 1));
        QCOMPARE(muteState(p1), 0);
        // No solo left: everything not muted plays.
        QVERIFY(pm().setPlaylistLaneSolo(1, false));
        QVERIFY(pm().setPlaylistLaneSolo(2, false));
        QCOMPARE(muteState(p0), 0);
        QCOMPARE(muteState(p1), 0);
        QCOMPARE(muteState(p2), 1);
    }

    // A pattern clip that becomes an ordinary clip (moved to another track)
    // drops the mute its lane gave it: ordinary clips have no lane, and no
    // control could unmute them. Undo brings tags and mute back together,
    // without writing anything (redo stays possible).
    void clipLeavingItsPlacementDropsTheLaneMute()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        QVERIFY(p0 > 0);
        QVERIFY(pm().setPlaylistLaneSolo(1, true));   // lane 0 silent through another lane's solo
        QCOMPARE(muteState(p0), 1);
        te::EditItemID clipId;
        for (const auto& id : clipIdsOf(p0))
            if (auto* mc = midiClip(id); mc && mc->getClipTrack() == kick_) clipId = id;
        QVERIFY(clipId.isValid());

        um().beginNewTransaction("Move Clip");
        QVERIFY(midiClip(clipId)->moveTo(*hat_));
        TestHarness::pump(50);
        auto* clip = midiClip(clipId);
        QVERIFY(clip && clip->getClipTrack() == hat_);
        QVERIFY(!clip->state.hasProperty("OpenDaw_patternId"));
        QVERIFY(!clip->state.hasProperty("OpenDaw_laneMuted"));
        QVERIFY2(!clip->isMuted(), "the ordinary clip kept its lane's mute");
        QCOMPARE(muteState(p0), 1);   // the rest of the placement is still silent
        QVERIFY(pm().setPlaylistLaneSolo(1, false));
        QVERIFY(!midiClip(clipId)->isMuted());

        // Undo the unsolo, then the move.
        QVERIFY(um().undo());
        QVERIFY(um().undo());
        TestHarness::pump(50);
        clip = midiClip(clipId);
        QVERIFY(clip && clip->getClipTrack() == kick_);
        QVERIFY(clip->state.hasProperty("OpenDaw_patternId"));
        QVERIFY(clip->isMuted());
        QCOMPARE(muteState(p0), 1);
        QVERIFY2(um().canRedo(), "processing the restored clip wrote an undo step");
    }

    // Pasted copies of pattern clips get their lane's mute, whatever the
    // lane was when they were copied, in the paste's undo step.
    void pastedCopiesTakeTheirLaneMute()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        QVERIFY(p0 > 0);
        te::MidiClip* source = nullptr;
        for (const auto& id : clipIdsOf(p0))
            if (auto* mc = midiClip(id); mc && mc->getClipTrack() == kick_) source = mc;
        QVERIFY(source);
        const auto copiedPlaying = source->state.createCopy();
        QVERIFY(pm().setPlaylistLaneMuted(0, true));
        const auto copiedMuted = source->state.createCopy();
        QVERIFY(bool(copiedMuted.getProperty(te::IDs::mute)));

        // As TimelineView::pasteClips does it.
        auto paste = [&](const juce::ValueTree& copied, double beat) {
            um().beginNewTransaction("Paste");
            auto s = copied.createCopy();
            te::EditItemID::remapIDs(s, nullptr, harness().edit());
            kick_->state.appendChild(s, &um());
            const auto id = te::EditItemID::fromID(s);
            if (auto* c = kick_->findClipForID(id))
                c->setStart(harness().edit().tempoSequence.toTime(tracktion::BeatPosition::fromBeats(beat)), false, true);
            TestHarness::pump(50);
            return id;
        };

        // Copied while the lane played, pasted after muting it: silent.
        te::EditItemID pasted;
        {
            UndoCounter u;
            pasted = paste(copiedPlaying, 8.0);
            QCOMPARE(u.added(), 1);   // the mute joined the paste
        }
        auto* mc = midiClip(pasted);
        QVERIFY(mc && mc->state.hasProperty("OpenDaw_patternId"));
        QVERIFY2(mc->isMuted(), "a block pasted on a muted lane plays");
        QVERIFY(um().undo());
        TestHarness::pump(50);
        QVERIFY(!midiClip(pasted));

        // Copied while muted, pasted after unmuting: plays, like the rest.
        QVERIFY(pm().setPlaylistLaneMuted(0, false));
        pasted = paste(copiedMuted, 12.0);
        mc = midiClip(pasted);
        QVERIFY(mc && mc->state.hasProperty("OpenDaw_patternId"));
        QVERIFY2(!mc->isMuted(), "a block pasted on an unmuted lane is silent");
        QVERIFY(!mc->state.hasProperty("OpenDaw_laneMuted"));
        for (const auto& pl : pm().placements(0)) {
            QCOMPARE(pl.lane, 0);
            QCOMPARE(muteState(pl.placementId), 0);
        }
    }

    // A frozen track's clips stay muted whatever its lanes do (rename,
    // solo elsewhere), and unfreezing gives pattern clips their lane's mute
    // back instead of unmuting them all.
    void freezeAndLaneMuteKeepTheirOwnClipMutes()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        QVERIFY(p0 > 0);
        te::EditItemID kickClip, snareClip;
        for (const auto& id : clipIdsOf(p0))
            if (auto* mc = midiClip(id)) (mc->getClipTrack() == kick_ ? kickClip : snareClip) = id;
        QVERIFY(kickClip.isValid() && snareClip.isValid());

        em().freezeTrack(*kick_);
        if (!em().isTrackFrozen(kick_))
            QSKIP("freezing (an offline render of the track) does not run here");
        QVERIFY(midiClip(kickClip)->isMuted());

        QVERIFY(pm().setPlaylistLaneName(0, QStringLiteral("Drums")));
        QVERIFY(pm().setPlaylistLaneSolo(1, true));   // lane 0 silent
        QVERIFY(midiClip(snareClip)->isMuted());
        QVERIFY(pm().setPlaylistLaneSolo(1, false));
        QVERIFY(!midiClip(snareClip)->isMuted());
        QVERIFY2(midiClip(kickClip)->isMuted(), "a lane write unmuted a frozen track's clip");

        // Muted while frozen, then unfrozen: the lane's mute holds.
        QVERIFY(pm().setPlaylistLaneMuted(0, true));
        em().unfreezeTrack(*kick_);
        QVERIFY(!em().isTrackFrozen(kick_));
        TestHarness::pump(20);
        QVERIFY2(midiClip(kickClip)->isMuted(), "unfreezing unmuted a clip of a muted lane");
        QCOMPARE(muteState(p0), 1);
        QVERIFY(pm().setPlaylistLaneMuted(0, false));
        QCOMPARE(muteState(p0), 0);

        // Frozen while the lane is muted, unmuted while frozen, unfrozen:
        // it plays (the freeze never muted it, the lane let go of it).
        QVERIFY(pm().setPlaylistLaneMuted(0, true));
        em().freezeTrack(*kick_);
        QVERIFY(em().isTrackFrozen(kick_));
        QVERIFY(pm().setPlaylistLaneMuted(0, false));
        QVERIFY(midiClip(kickClip)->isMuted());
        em().unfreezeTrack(*kick_);
        TestHarness::pump(20);
        QCOMPARE(muteState(p0), 0);
    }

    // ── Insert, move, delete lanes ──────────────────────────────────────────

    void moveInsertAndDeleteLanes()
    {
        const int a = setUpPattern("A");
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        const int p1 = pm().placePattern(a, 4.0, 1);
        const int p2 = pm().placePattern(a, 8.0, 2);
        QVERIFY(p0 > 0 && p1 > 0 && p2 > 0);
        QVERIFY(pm().setPlaylistLaneName(1, "Bass"));
        QVERIFY(pm().setPlaylistLaneMuted(1, true));
        QCOMPARE(muteState(p1), 1);

        // Move lane 1 up: it swaps with lane 0, settings and blocks.
        {
            UndoCounter u;
            QVERIFY(pm().movePlaylistLane(1, 0));
            QCOMPARE(u.added(), 1);
        }
        QCOMPARE(laneOf(p1), 0);
        QCOMPARE(laneOf(p0), 1);
        QCOMPARE(laneOf(p2), 2);
        QCOMPARE(pm().playlistLane(0).name, QStringLiteral("Bass"));
        QVERIFY(pm().playlistLane(0).muted);
        QCOMPARE(pm().playlistLane(1).name, QStringLiteral("Playlist 2"));
        QCOMPARE(muteState(p1), 1);
        QCOMPARE(muteState(p0), 0);
        QVERIFY(um().undo());
        TestHarness::pump(20);
        QCOMPARE(laneOf(p1), 1);
        QCOMPARE(laneOf(p0), 0);
        QCOMPARE(pm().playlistLane(1).name, QStringLiteral("Bass"));

        // Move down twice (lane 0 to lane 2): the others shift up.
        QVERIFY(pm().movePlaylistLane(0, 2));
        QCOMPARE(laneOf(p0), 2);
        QCOMPARE(laneOf(p1), 0);
        QCOMPARE(laneOf(p2), 1);
        QVERIFY(um().undo());
        TestHarness::pump(20);

        // Insert above lane 1: lanes 1.. move down.
        {
            UndoCounter u;
            QVERIFY(pm().insertPlaylistLane(1));
            QCOMPARE(u.added(), 1);
        }
        QCOMPARE(laneOf(p0), 0);
        QCOMPARE(laneOf(p1), 2);
        QCOMPARE(laneOf(p2), 3);
        QCOMPARE(pm().playlistLane(2).name, QStringLiteral("Bass"));
        QVERIFY(!pm().playlistLane(1).customName);
        QCOMPARE(muteState(p1), 1);
        QVERIFY(um().undo());
        TestHarness::pump(20);
        QCOMPARE(laneOf(p1), 1);

        // Delete lane 1: its block goes, the lanes after it move up, one undo step.
        {
            UndoCounter u;
            QVERIFY(pm().removePlaylistLane(1));
            QCOMPARE(u.added(), 1);
        }
        TestHarness::pump(20);
        QVERIFY(!placementById(p1));
        QCOMPARE(laneOf(p0), 0);
        QCOMPARE(laneOf(p2), 1);
        QVERIFY(!pm().playlistLane(1).customName);
        QVERIFY(!pm().playlistLane(1).muted);
        QCOMPARE(muteState(p2), 0);
        QVERIFY(um().undo());
        TestHarness::pump(20);
        QVERIFY(placementById(p1));
        QCOMPARE(laneOf(p1), 1);
        QCOMPARE(laneOf(p2), 2);
        QCOMPARE(pm().playlistLane(1).name, QStringLiteral("Bass"));
        QCOMPARE(muteState(p1), 1);

        // Older clips without a stored lane keep the lane they are shown on.
        const juce::Identifier kLaneProp("OpenDaw_playlistLane");
        const auto legacy = placementById(p0);
        QVERIFY(legacy);
        for (const auto& id : legacy->clipIds) midiClip(id)->state.removeProperty(kLaneProp, nullptr);
        QCOMPARE(laneOf(p0), 0);   // pattern A is the first pattern
        QVERIFY(pm().insertPlaylistLane(0));
        QCOMPARE(laneOf(p0), 1);
        QCOMPARE(laneOf(p1), 2);

        // Deleting an empty lane past the end changes nothing.
        QVERIFY(pm().removePlaylistLane(40));
        QCOMPARE(int(pm().placements(0).size()), 3);
    }

    // ── Agent tools ─────────────────────────────────────────────────────────

    void tools()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        const int p2 = pm().placePattern(a, 0.0, 2);
        QVERIFY(p0 > 0 && p2 > 0);

        OD_CALL_OK(listed, "list_playlist_lanes", QJsonObject{});
        const auto lanes = listed.value("lanes").toArray();
        QCOMPARE(int(lanes.size()), 3);
        QCOMPARE(lanes[0].toObject().value("name").toString(), QStringLiteral("Playlist 1"));
        QCOMPARE(lanes[0].toObject().value("placement_count").toInt(), 1);
        QCOMPARE(lanes[1].toObject().value("placement_count").toInt(), 0);
        QVERIFY(lanes[1].toObject().value("color").isNull());
        QCOMPARE(listed.value("any_solo").toBool(true), false);

        OD_CALL_OK(set, "set_playlist_lane",
                   (QJsonObject{{"lane", 2}, {"name", "Drums"}, {"color", "#22aa44"}, {"muted", true}}));
        QCOMPARE(set.value("name").toString(), QStringLiteral("Drums"));
        QCOMPARE(set.value("color").toString(), QStringLiteral("#22aa44"));
        QCOMPARE(set.value("muted").toBool(), true);
        QCOMPARE(set.value("effectively_muted").toBool(), true);
        QCOMPARE(set.value("placement_count").toInt(), 1);
        QCOMPARE(muteState(p2), 1);

        OD_CALL_OK(solo, "set_playlist_lane", (QJsonObject{{"lane", 1}, {"solo", true}}));
        QCOMPARE(solo.value("solo").toBool(), true);
        QCOMPARE(muteState(p0), 1);
        OD_CALL_OK(listed2, "list_playlist_lanes", QJsonObject{});
        QCOMPARE(listed2.value("any_solo").toBool(), true);
        QVERIFY2(listed2.value("lanes").toArray()[0].toObject().value("effectively_muted").toBool(),
                 qPrintable(dump(listed2)));

        // One undo step per call: the solo, then the whole first call.
        OD_CALL_OK(u1, "undo", QJsonObject{});
        QVERIFY(!pm().anyPlaylistLaneSoloed());
        QCOMPARE(muteState(p0), 0);
        OD_CALL_OK(u2, "undo", QJsonObject{});
        QCOMPARE(pm().playlistLane(2).name, QStringLiteral("Playlist 3"));
        QVERIFY(!pm().playlistLane(2).colour.isValid());
        QVERIFY(!pm().playlistLane(2).muted);
        QCOMPARE(muteState(p2), 0);

        // "" restores defaults.
        OD_CALL_OK(named, "set_playlist_lane", (QJsonObject{{"lane", 0}, {"name", "Lead"}, {"color", "#123456"}}));
        OD_CALL_OK(reset, "set_playlist_lane", (QJsonObject{{"lane", 0}, {"name", ""}, {"color", ""}}));
        QCOMPARE(reset.value("name").toString(), QStringLiteral("Playlist 1"));
        QVERIFY(reset.value("color").isNull());

        // Errors.
        OD_CALL_ERR(e1, "set_playlist_lane", (QJsonObject{{"lane", 0}}));
        QCOMPARE(TestHarness::errorCode(e1), QStringLiteral("INVALID_ARGUMENT"));
        OD_CALL_ERR(e2, "set_playlist_lane", (QJsonObject{{"lane", 0}, {"color", "red"}}));
        QCOMPARE(TestHarness::errorCode(e2), QStringLiteral("INVALID_ARGUMENT"));
        OD_CALL_ERR(e3, "set_playlist_lane", (QJsonObject{{"lane", -1}, {"muted", true}}));
        OD_CALL_ERR(e4, "set_playlist_lane", (QJsonObject{{"lane", 1.5}, {"muted", true}}));
        OD_CALL_ERR(e5, "set_playlist_lane", (QJsonObject{{"lane", 0}, {"volume", 3}}));
        OD_CALL_ERR(e6, "set_playlist_lane", (QJsonObject{{"muted", true}}));
        OD_CALL_ERR(e7, "set_playlist_lane", (QJsonObject{{"lane", 0}, {"muted", "yes"}}));
        QVERIFY(!pm().playlistLane(0).muted);
    }

    // ── The header widget, offscreen ────────────────────────────────────────

    void headerShowsSettingsAndEditsThem()
    {
        const int a = setUpPattern();
        QVERIFY(a > 0);
        const int p0 = pm().placePattern(a, 0.0, 0);
        const int p1 = pm().placePattern(a, 4.0, 1);
        QVERIFY(p0 > 0 && p1 > 0);
        QVERIFY(pm().setPlaylistLaneName(1, "Bass"));
        QVERIFY(pm().setPlaylistLaneColour(1, QColor("#cc3300")));
        QSettings().setValue(QString::fromLatin1(playlist::kShowChannelTracksKey), false);

        TimelineView view(&em());
        view.resize(1200, 800);
        view.setPatternManager(&pm());
        view.show();
        TestHarness::pump(50);

        auto* header = view.patternLaneHeader();
        QVERIFY(header && !header->isHidden());
        QCOMPARE(header->laneCount(), 3);
        auto* r1 = header->row(1);
        QVERIFY(r1 && r1->isVisible());
        QCOMPARE(r1->nameLabel()->text(), QStringLiteral("Bass"));
        QCOMPARE(r1->info().colour, QColor("#cc3300"));
        QCOMPARE(header->row(0)->nameLabel()->text(), QStringLiteral("Playlist 1"));
        // Rows line up with the lanes.
        QCOMPARE(r1->geometry().top(), int(std::round(header->laneHeight())));

        // A setting changed elsewhere (an agent tool, undo) shows up.
        QVERIFY(pm().setPlaylistLaneName(0, "Lead"));
        QTRY_COMPARE(header->row(0)->nameLabel()->text(), QStringLiteral("Lead"));

        // Renaming an empty lane past the last block keeps it (and adds a new empty one).
        QVERIFY(pm().setPlaylistLaneName(2, "Fx"));
        QTRY_COMPARE(view.patternLaneCount(), 4);

        // The mute LED: lit while playing; a click mutes the lane (applied
        // from the event loop), the block dims, the clips go silent.
        QVERIFY(r1->muteButton()->isChecked());
        r1->muteButton()->click();
        QTRY_VERIFY(pm().playlistLane(1).muted);
        QCOMPARE(muteState(p1), 1);
        auto blockMuted = [&](int placementId) {
            for (auto* item : view.findChild<QGraphicsView*>()->scene()->items())
                if (item->type() == PatternBlockItem::Type
                    && static_cast<PatternBlockItem*>(item)->placementId() == placementId)
                    return static_cast<PatternBlockItem*>(item)->block().muted;
            return false;
        };
        QTRY_VERIFY(blockMuted(p1));
        r1 = header->row(1);
        QVERIFY(!r1->muteButton()->isChecked());
        QVERIFY(!blockMuted(p0));
        // Solo button.
        header->row(0)->soloButton()->click();
        QTRY_VERIFY(pm().playlistLane(0).solo);
        QTRY_VERIFY(header->row(2)->info().effectivelyMuted);
        QVERIFY(um().undo());   // the solo
        QTRY_VERIFY(!header->row(0)->soloButton()->isChecked());
        QVERIFY(!pm().anyPlaylistLaneSoloed());

        // In-place rename: Enter commits (one undo step), Esc cancels.
        header->startRename(1);
        auto* editor = header->row(1)->renameEditor();
        QVERIFY(editor && editor->isVisible());
        QCOMPARE(editor->text(), QStringLiteral("Bass"));
        editor->selectAll();
        QTest::keyClicks(editor, "Sub Bass");
        UndoCounter u;
        QTest::keyClick(editor, Qt::Key_Return);
        QTRY_COMPARE(pm().playlistLane(1).name, QStringLiteral("Sub Bass"));
        QCOMPARE(u.added(), 1);
        QVERIFY(!header->row(1)->renameEditor());
        QTRY_COMPARE(header->row(1)->nameLabel()->text(), QStringLiteral("Sub Bass"));

        header->startRename(1);
        editor = header->row(1)->renameEditor();
        QVERIFY(editor);
        editor->selectAll();
        QTest::keyClicks(editor, "Nope");
        QTest::keyClick(editor, Qt::Key_Escape);
        TestHarness::pump(50);
        QVERIFY(!header->row(1)->renameEditor());
        QCOMPARE(pm().playlistLane(1).name, QStringLiteral("Sub Bass"));
        QCOMPARE(header->row(1)->nameLabel()->text(), QStringLiteral("Sub Bass"));

        // Double-clicking the name opens the editor too.
        auto* r0 = header->row(0);
        const QPoint namePos = r0->nameLabel()->geometry().center();
        QTest::mouseDClick(r0, Qt::LeftButton, Qt::NoModifier, namePos);
        TestHarness::pump(20);
        QVERIFY(r0->renameEditor());
        QTest::keyClick(r0->renameEditor(), Qt::Key_Escape);
        TestHarness::pump(20);
        QVERIFY(!r0->renameEditor());
    }
};

OD_REGISTER_TEST(TestPlaylistLaneSettings)
#include "tst_PlaylistLaneSettings.moc"
