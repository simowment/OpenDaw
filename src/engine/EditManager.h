#pragma once

#include "AudioEngine.h"
#include "LoudnessMeter.h"
#include <atomic>
#include <tracktion_engine/tracktion_engine.h>
#include <QObject>
#include <QColor>
#include <QString>
#include <QList>
#include <QVector>
#include <QTimer>
#include <QElapsedTimer>
#include <unordered_set>
#include <map>
#include <string>
#include <memory>
#include <functional>

namespace OpenDaw {

class LooperEngine;
class AudioDeviceController;

struct InputSource {
    juce::String deviceName;
    QString displayName;
};

enum class ExportFormat { WAV, FLAC, OGG, MP3 };

// Stems: one file per track, or per group (each bus with the tracks routed
// into it; tracks going straight to Master get their own file).
enum class StemMode { None, Tracks, Groups };

struct ExportSettings {
    juce::File destFile;            // the file, or the folder for stems
    double sampleRate = 44100.0;
    int bitDepth = 24;
    bool normalize = false;
    ExportFormat format = ExportFormat::WAV;
    int oggQuality = 5;
    int mp3Bitrate = 320;
    tracktion::TimeRange range;     // empty: the whole song
    bool dither = true;             // adds noise-shaped dither to 16-bit WAV/FLAC
    bool useMasterPlugins = true;
    StemMode stems = StemMode::None;
    QString stemPattern = "{project} - {name}";
    // Extra render time after the range so reverb and delay tails can decay
    // (Renderer::Parameters::endAllowance). The render stops early once the
    // tail goes silent. 0: the file ends exactly at the range end.
    double tailSeconds = 0.0;
    // True when the caller already holds the render claim (tryClaimRender()
    // on the GUI thread before starting a worker); exportMix then neither
    // claims nor releases it.
    bool renderClaimed = false;
};

class EditManager : public QObject {
    Q_OBJECT

public:
    explicit EditManager(AudioEngine& engine, QObject* parent = nullptr);
    ~EditManager() override;

    void newEdit();
    bool loadEdit(const juce::File& file);
    bool saveEdit();
    bool saveEditAs(const juce::File& file);

    te::Edit*      edit()      { return edit_.get(); }
    LooperEngine&  looper()    { return *looper_; }
    // For changes made outside EditManager (the looper's prints): marks the
    // project changed and refreshes the views.
    void notifyEdited() { markDirtyAndNotify(); }

    // ── Signal batching ─────────────────────────────────────────────────────
    // While a batch is open, tracksChanged / routingChanged / editChanged
    // emitted by EditManager's own methods are deferred and sent once each
    // (tracksChanged first) when the outermost batch ends. Only for
    // composite operations that do not delete tracks (adding a track, its
    // instrument and MIDI flag is one refresh instead of three). Nestable.
    void beginSignalBatch();
    void endSignalBatch();
    struct ScopedSignalBatch {
        explicit ScopedSignalBatch(EditManager& m) : m_(m) { m_.beginSignalBatch(); }
        ~ScopedSignalBatch() { m_.endSignalBatch(); }
        ScopedSignalBatch(const ScopedSignalBatch&) = delete;
        ScopedSignalBatch& operator=(const ScopedSignalBatch&) = delete;
    private:
        EditManager& m_;
    };

    // ── Undo grouping ───────────────────────────────────────────────────────
    // While a group is open, EditManager methods do not call
    // UndoManager::beginNewTransaction themselves, so a caller (the agent
    // tool executor, run_batch) gets everything in its own single
    // transaction. Nestable.
    void beginUndoGroup();
    void endUndoGroup();
    bool inUndoGroup() const { return undoGroupDepth_ > 0; }

    // ── Render claim (GUI thread) ───────────────────────────────────────────
    // Claim before starting a render on a worker thread so nothing can mutate
    // the Edit between the claim and the worker starting. false if a render
    // is already running.
    bool tryClaimRender();
    void releaseRender();
    // RAII form: claimed() says whether the claim was taken; releases it on
    // destruction only if it was.
    struct ScopedRenderClaim {
        explicit ScopedRenderClaim(EditManager& m) : m_(m), claimed_(m.tryClaimRender()) {}
        ~ScopedRenderClaim() { if (claimed_) m_.releaseRender(); }
        bool claimed() const { return claimed_; }
        ScopedRenderClaim(const ScopedRenderClaim&) = delete;
        ScopedRenderClaim& operator=(const ScopedRenderClaim&) = delete;
    private:
        EditManager& m_;
        bool claimed_;
    };

    // ── Render session (message thread only) ────────────────────────────────
    // Holds te::Edit::ScopedRenderStatus: frees the live playback context so
    // the offline render graph is the only thing processing the Edit's
    // plugins, and rebuilds it (plugins re-initialised at the device rate)
    // when the outermost session ends, if it was active before. Nestable.
    // exportMix opens one itself when it runs on the message thread. A caller
    // that runs exportMix on a worker thread should open the session on the
    // GUI thread before starting the worker and end it after the worker has
    // finished, e.g.
    //     if (!em.tryClaimRender()) -> busy
    //     em.beginRenderSession();
    //     settings.renderClaimed = true;
    //     auto f = QtConcurrent::run([&] { return em.exportMix(settings, cb); });
    //     while (!f.isFinished()) QApplication::processEvents(...);
    //     em.endRenderSession();
    //     em.releaseRender();
    // (exportMix falls back to opening one through callBlocking when it runs
    // on a worker thread without a session.)
    void beginRenderSession();
    void endRenderSession();
    bool inRenderSession() const { return renderSessionDepth_.load() > 0; }
    struct ScopedRenderSession {
        explicit ScopedRenderSession(EditManager& m) : m_(m) { m_.beginRenderSession(); }
        ~ScopedRenderSession() { m_.endRenderSession(); }
        ScopedRenderSession(const ScopedRenderSession&) = delete;
        ScopedRenderSession& operator=(const ScopedRenderSession&) = delete;
    private:
        EditManager& m_;
    };
    AudioEngine&   audioEngine() { return audioEngine_; }
    te::TransportControl& transport();

    te::AudioTrack* addAudioTrack();
    te::AudioTrack* addMidiTrack();
    void removeTrack(te::Track* track);
    int  trackCount() const;
    te::AudioTrack* getAudioTrack(int index) const;
    juce::Array<te::AudioTrack*> getAudioTracks() const;

    void addAudioClipToTrack(te::AudioTrack& track,
                             const juce::File& audioFile,
                             double startBeat);

    te::MidiClip* addMidiClipToTrack(te::AudioTrack& track,
                                     double startBeat, double lengthBeats);
    te::MidiClip* importMidiFileToTrack(te::AudioTrack& track,
                                        const juce::File& midiFile,
                                        double startBeat);

    bool isMidiTrack(te::AudioTrack* track) const;
    bool isTrackMono(te::AudioTrack* track) const;
    void setTrackMono(te::AudioTrack& track, bool mono);
    te::Plugin* getTrackInstrument(te::AudioTrack* track) const;
    void setTrackInstrument(te::AudioTrack& track,
                            const juce::PluginDescription& desc);
    void removeTrackInstrument(te::AudioTrack& track);
    // A sound from the built-in General MIDI set (bank 128 is drum kits).
    // Replaces any other instrument; one undo step.
    void setTrackBuiltInInstrument(te::AudioTrack& track, int bank, int program);

    void markAsMidiTrack(te::AudioTrack* track);

    void trimNotesToClipBounds(te::MidiClip& clip);
    bool isClipValid(te::Clip* clip) const;
    void removeClip(te::Clip* clip);

    // Track colours (headers, clips, mixer): a slot in the current theme's palette.
    QColor getTrackColour(te::Track* track) const;
    void setTrackColourSlot(te::Track& track, int slot);

    // Piano hand split. Notes of every MIDI clip on a track, in a stable order
    // (clip order, then sequence order) shared by the analysis and the split.
    struct TrackNoteRef {
        te::MidiClip* clip = nullptr;
        te::MidiNote* note = nullptr;
    };
    std::vector<TrackNoteRef> getTrackMidiNotes(te::AudioTrack* track) const;
    // Duplicates `track` just below itself (same instrument, effects and mix),
    // then keeps the right-hand notes on the original and the left-hand notes on
    // the copy. isLeftHand is indexed like getTrackMidiNotes(). One undo step.
    // Returns the left-hand track, or nullptr if the notes no longer match.
    te::AudioTrack* splitTrackByHands(te::AudioTrack& track,
                                      const std::vector<bool>& isLeftHand);

    QList<InputSource> getAvailableInputSources() const;
    QList<InputSource> getAvailableMidiInputSources() const;
    void assignInputToTrack(te::AudioTrack& track, const juce::String& deviceName);
    void assignMidiInputToTrack(te::AudioTrack& track, const juce::String& deviceName);
    void clearTrackInput(te::AudioTrack& track);
    QString getTrackInputName(te::AudioTrack* track) const;
    void setTrackRecordEnabled(te::AudioTrack& track, bool enabled);
    bool isTrackRecordEnabled(te::AudioTrack* track) const;

    // Recording. Every entry point (button, R key, AI) goes through these so
    // punch, pre-roll and post-roll behave the same.
    void startRecording();
    void toggleRecording();
    // Punch: recording only happens between the loop/punch markers. Punch and
    // loop share the ruler range and are exclusive (Tracktion records in one
    // mode or the other).
    bool isPunchEnabled() const;
    void setPunchEnabled(bool enabled);
    // Bars played before the punch-in, and after the punch-out before stopping.
    int  preRollBars() const;
    void setPreRollBars(int bars);
    int  postRollBars() const;
    void setPostRollBars(int bars);
    // Gives the loop/punch range a default of 4 bars from the playhead's bar
    // when it is empty.
    void ensureLoopRange();

    // Takes: every audio recording pass on a track is kept as a take. The
    // track's clips are the comp; a take lane shows each take, and comping
    // copies part of a take onto the track. Times are edit seconds.
    struct TakeInfo {
        int id = 0;
        QString name;
        juce::File file;
        double start = 0.0;    // where the take sits on the timeline
        double offset = 0.0;   // where in the file it starts
        double length = 0.0;
    };
    std::vector<TakeInfo> getTakes(te::AudioTrack* track) const;
    // Copies [startSec, endSec] of a take onto the track, replacing what was
    // there. One undo step.
    bool compTake(te::AudioTrack& track, int takeId, double startSec, double endSec);
    bool useWholeTake(te::AudioTrack& track, int takeId);
    void deleteTake(te::AudioTrack& track, int takeId);
    void deleteUnusedTakes(te::AudioTrack& track);
    // The take a clip was comped from, or 0.
    static int clipTakeId(const te::Clip* clip);
    // Timeline ranges (seconds) of the track's clips that come from a take.
    std::vector<std::pair<double, double>> takeUsedRanges(te::AudioTrack* track, int takeId) const;
    te::AudioTrack* findAudioTrack(te::EditItemID id) const;

    // Editing across tracks. Each call is one undo step. With ripple, clips
    // after the removed audio move left to close the gap on their track.
    void deleteTimeRange(const juce::Array<te::AudioTrack*>& tracks,
                         tracktion::TimeRange range, bool ripple);
    void splitTracksAt(const juce::Array<te::AudioTrack*>& tracks,
                       tracktion::TimePosition time);
    void deleteClips(const std::vector<te::Clip*>& clips, bool ripple);
    // Moves every clip on the track that starts at or after `from`.
    void shiftClipsAfter(te::AudioTrack& track, tracktion::TimePosition from,
                         tracktion::TimeDuration delta);
    // Audio clips crossfade with the clips they overlap, unless switched off
    // on that clip.
    static void ensureAutoCrossfade(te::Clip* clip);

    // Output routing
    bool wouldCreateCycle(te::AudioTrack* src, te::AudioTrack* dest) const;
    void setTrackOutputToMaster(te::AudioTrack& track);
    void setTrackOutputToTrack(te::AudioTrack& src, te::AudioTrack& dest);
    void clearTrackOutput(te::AudioTrack& track);
    te::AudioTrack* getTrackOutputDestination(te::AudioTrack* track) const;
    bool isTrackOutputDisconnected(te::AudioTrack* track) const;
    QString getTrackOutputName(te::AudioTrack* track) const;
    // Direct outs: a track can skip Master and play straight out of another
    // hardware output (a cue mix, or one output of a multi-output interface).
    struct OutputDeviceInfo {
        juce::String id;
        QString name;
        bool isMain = false;   // the device Master plays through
    };
    QList<OutputDeviceInfo> getAudioOutputDevices() const;
    void setTrackOutputToDevice(te::AudioTrack& track, const juce::String& deviceID);
    // Empty unless the track goes straight to a device other than Master's.
    juce::String getTrackDirectOutputID(te::AudioTrack* track) const;
    // Every place a track's output can go, for menus and combo boxes. Keys are
    // "master", "none", "track:<id>" or "device:<id>".
    struct OutputChoice {
        QString label;
        QString key;
    };
    QList<OutputChoice> getOutputChoices(te::AudioTrack* track) const;
    QString currentOutputKey(te::AudioTrack* track) const;
    void setTrackOutputByKey(te::AudioTrack& track, const QString& key);

    // Bus tracks
    te::AudioTrack* addBusTrack();
    bool isBusTrack(te::AudioTrack* track) const;
    juce::Array<te::AudioTrack*> getBusTracks() const;
    juce::Array<te::AudioTrack*> getNonBusAudioTracks() const;
    // A bus named after `effectName` with that effect on it, ready to take sends.
    te::AudioTrack* addFxBus(const QString& effectName);

    // Aux sends: a copy of a track's signal, at its own level, into a bus, while
    // the track's output keeps going where it goes. Post-fader sends follow the
    // track's fader; pre-fader sends ignore it.
    struct SendInfo {
        te::AudioTrack* bus = nullptr;
        te::AuxSendPlugin* plugin = nullptr;
        float gainDb = 0.0f;
        bool preFader = false;
        bool muted = false;
        bool phaseInverted = false;
    };
    std::vector<SendInfo> getTrackSends(te::AudioTrack* track) const;
    bool canSendTo(te::AudioTrack* src, te::AudioTrack* bus) const;
    te::AuxSendPlugin* addSend(te::AudioTrack& src, te::AudioTrack& bus,
                               float gainDb = -6.0f, bool preFader = false);
    void removeSend(te::AudioTrack& src, te::AudioTrack& bus);
    void setSendGainDb(te::AudioTrack& src, te::AudioTrack& bus, float gainDb);
    void setSendPreFader(te::AudioTrack& src, te::AudioTrack& bus, bool preFader);
    void setSendMuted(te::AudioTrack& src, te::AudioTrack& bus, bool muted);
    void setSendPhaseInverted(te::AudioTrack& src, te::AudioTrack& bus, bool inverted);
    // Plugins the app manages itself and never lists as effects.
    static bool isInternalPlugin(te::Plugin* plugin);
    // Where a new effect goes: after the instrument and other effects, before
    // the fader, so the fader sets the level without changing the effect's input.
    static int effectInsertIndex(te::PluginList& list);

    // Input device renaming (persisted in edit state)
    void setInputDisplayName(const juce::String& deviceName, const QString& customName);
    QString getInputDisplayName(const juce::String& deviceName) const;

    // Routing layout persistence
    void saveRoutingLayout(const QMap<QString, QPointF>& positions);
    QMap<QString, QPointF> loadRoutingLayout() const;

    // Track display order (decoupled from engine order)
    void saveTrackDisplayOrder(const QVector<te::EditItemID>& order);
    QVector<te::EditItemID> loadTrackDisplayOrder() const;
    juce::Array<te::AudioTrack*> getAudioTracksInDisplayOrder();

    // Track folders (organizational grouping)
    struct FolderInfo {
        int id = 0;
        QString name;
        bool collapsed = false;
    };

    struct DisplayItem {
        enum Type { Folder, Track };
        Type type = Track;
        te::AudioTrack* track = nullptr;
        int folderId = 0;
        int parentFolderId = 0;
    };

    int addFolder(const QString& name, te::AudioTrack* insertBefore = nullptr);
    void removeFolder(int folderId);
    void renameFolder(int folderId, const QString& name);
    void setFolderCollapsed(int folderId, bool collapsed);
    bool isFolderCollapsed(int folderId) const;
    QString getFolderName(int folderId) const;
    void moveTrackToFolder(te::AudioTrack* track, int folderId);
    int getTrackFolderId(te::AudioTrack* track) const;
    QVector<FolderInfo> getFolders() const;
    QVector<DisplayItem> getDisplayItems();
    void saveDisplayItems(const QVector<DisplayItem>& items);
    void saveRawDisplayOrder(const QStringList& entries);
    QStringList loadRawDisplayOrder() const;

    void midiPanic();

    void suspendEngine();
    void resumeEngine();
    bool isEngineSuspended() const { return engineSuspended_; }

    void undo();
    void redo();

    double getBpm() const;
    void   setBpm(double bpm);
    int    getTimeSigNumerator() const;
    int    getTimeSigDenominator() const;
    void   setTimeSignature(int num, int den);

    juce::File currentFile() const { return currentFile_; }
    // After loading an autosave for session recovery: the project is the
    // original file again (or Untitled when it never had one), with unsaved
    // changes, so saving never writes into the autosave folder.
    void adoptRecoveredEdit(const juce::File& originalFile);
    bool hasUnsavedChanges() const { return hasUnsavedChanges_; }

    void startAutosave();
    void stopAutosave();
    void clearAutosave();
    // Held while session recovery is unresolved (the recovery dialog is up):
    // no autosave tick writes anything until it is released.
    void setAutosaveHeld(bool held);
    bool autosaveHeld() const { return autosaveHeld_; }
    // One autosave tick now. False when skipped: held, a render running, or
    // a new Untitled project nobody touched yet (nothing to recover).
    bool autosaveNow();
    static QString autosaveDir();
    struct RecoveryInfo {
        QString autosavePath;
        QString originalPath;
        QString timestamp;
    };
    static QList<RecoveryInfo> findRecoveryFiles();

    // Linked MIDI channel clips
    te::MidiClip* addLinkedMidiChannel(te::AudioTrack& track,
                                        te::MidiClip& referenceClip,
                                        int midiChannel,
                                        const QString& displayName = {});
    std::vector<te::MidiClip*> getLinkedMidiClips(te::AudioTrack* track,
                                                   te::MidiClip* referenceClip) const;
    bool isLinkedSecondary(te::MidiClip* clip) const;
    int linkedChannelCount(te::MidiClip* clip) const;
    void propagateClipPosition(te::MidiClip& primary);
    void setChannelName(te::MidiClip& clip, const QString& name);
    QString getChannelName(te::MidiClip* clip) const;

    // Automation parameter access
    QVector<te::AutomatableParameter*> getAutomatableParamsForTrack(te::AudioTrack* track) const;
    te::AutomatableParameter* getVolumeParam(te::AudioTrack* track) const;
    te::AutomatableParameter* getPanParam(te::AudioTrack* track) const;

    // Markers
    void ensureMarkerTrack();
    te::MarkerClip* addMarker(const QString& name, tracktion::TimePosition position);
    void removeMarker(te::MarkerClip* marker);
    juce::Array<te::MarkerClip*> getMarkers() const;

    // Export / Freeze / Bounce
    bool isRenderInProgress() const { return renderInProgress_; }

    // Set while playback has looping switched off until the playhead reaches the
    // loop start. Kept here, not in TransportBar, so a theme change's window
    // rebuild does not lose it.
    bool& loopActivationDeferred() { return loopActivationDeferred_; }
    // Blocking. Works on a worker thread while the message thread keeps
    // pumping, or directly on the message thread (Tracktion's callBlocking
    // then runs inline, as for freezeTrack). progressCallback runs on the
    // calling thread and may be null.
    // `outcome` (optional) tells a busy refusal (another render holds the
    // claim; lastExportError() is not touched then) from a real failure.
    enum class ExportOutcome { Ok, Busy, Failed };
    bool exportMix(const ExportSettings& settings,
                   std::function<void(float)> progressCallback,
                   ExportOutcome* outcome = nullptr);
    // Loudness of the last mix exportMix() wrote (not set by stem exports).
    LoudnessMeter::FileResult lastExportLoudness() const { return lastExportLoudness_; }
    // Why the last exportMix() call returned false (empty after a success).
    // Read it after exportMix() has returned.
    QString lastExportError() const { return lastExportError_; }

    // Stems. Each stem is its sources' share of the mix: everything else is
    // muted while it renders, and buses stay on, so a stem keeps the bus
    // processing and effect returns its sources go through, and the stems add
    // up to the mix. Message thread only; the mutes leave no undo history.
    struct Stem {
        QString name;
        std::vector<te::EditItemID> sources;
    };
    std::vector<Stem> planStems(StemMode mode) const;
    void applyStemMutes(const Stem& stem);
    void restoreStemMutes();
    // True between applyStemMutes() and restoreStemMutes(): a stem export is
    // using the mutes, so nobody else should change or restore them.
    bool stemMutesActive() const { return !savedMuteSolo_.empty(); }
    // The unmuted non-bus tracks heard through a bus, by output routing or
    // sends, directly or through other buses. Empty for a non-bus track.
    std::vector<te::EditItemID> busSources(te::AudioTrack* bus) const;
    QString projectName() const;
    static juce::String sanitizeForFilename(const juce::String& name);
    bool isTrackFrozen(te::AudioTrack* track) const;
    void freezeTrack(te::AudioTrack& track);
    void unfreezeTrack(te::AudioTrack& track);
    bool bounceTrackToAudio(te::AudioTrack& track);

    // Audio output (see AudioDeviceController). Why playback would be silent
    // now (no running device, engine off); empty while a device runs.
    QString audioOutputProblem() const;
    // Stops the transport (and recording) because the audio device went away
    // or changed under it; emits playbackBlocked(reason).
    void stopForAudioDeviceLoss(const QString& reason);
    // Stops playback whenever `devices` reports it was interrupted, and
    // re-attaches Tracktion's playback whenever it switched devices.
    void watchAudioDevices(AudioDeviceController* devices);
    // After the audio device changed under the engine: rebuilds Tracktion's
    // wave device list now (instead of on its async change message), enables
    // the new device's inputs and makes sure the Edit has a playback context
    // on it. Nothing while the engine is off on purpose.
    void reattachAudioDevices();

signals:
    // Playback was stopped or refused because no audio device runs; `reason`
    // is a status-bar line.
    void playbackBlocked(const QString& reason);
    void trackFreezeStateChanged(te::AudioTrack* track);
    void aboutToChangeEdit();
    void editChanged();
    void tracksChanged();
    void transportStateChanged();
    void routingChanged();
    // A send level or pre/post setting changed; cheaper than routingChanged.
    void sendChanged(te::AudioTrack* src, te::AudioTrack* bus);
    void midiClipDoubleClicked(te::MidiClip* clip);
    void midiClipSelected(te::MidiClip* clip);
    void midiClipModified(te::MidiClip* clip);
    void audioClipDoubleClicked(te::WaveAudioClip* clip);
    void audioClipSelected(te::WaveAudioClip* clip);
    void audioClipModified(te::WaveAudioClip* clip);
    void punchChanged(bool enabled);
    // A track's takes were added, removed or comped. newTakes > 0 when a
    // recording just added that many.
    void takesChanged(te::AudioTrack* track, int newTakes);

private:
    struct RecordingListener : te::TransportControl::Listener {
        explicit RecordingListener(EditManager& o) : owner(o) {}
        void recordingFinished(te::InputDeviceInstance&, te::EditItemID targetID,
                               const juce::ReferenceCountedArray<te::Clip>& clips) override;
        EditManager& owner;
    };
    void attachRecordingListener();
    void processRecordedClips(te::EditItemID trackId, const std::vector<te::EditItemID>& clipIds);
    int  registerRecordedClip(te::AudioTrack& track, te::WaveAudioClip& clip,
                              const std::vector<te::EditItemID>& justRecorded);
    int  addTakeEntry(te::AudioTrack& track, const juce::File& file, double start,
                      double offset, double length, const QString& name = {});
    void checkPostRoll();

    void teardownCurrentEdit();
    void createDefaultEdit();
    void ensureLevelMetersOnAllTracks();
    void assignMissingTrackColours();
    void enableAllWaveInputDevices();
    void clearTrackInputInternal(te::AudioTrack& track);

    void saveInputDisplayNames();
    void loadInputDisplayNames();
    void markDirtyAndNotify();
    // Emit, or defer while a signal batch is open. Deletions (removeTrack,
    // removeSend, undo, redo) emit directly instead, so views drop pointers
    // to freed objects at once.
    void emitTracksChanged();
    void emitRoutingChanged();
    void emitEditChanged();
    // beginNewTransaction, skipped while an undo group is open.
    void beginTransaction(const juce::String& name);

    void unfreezeAllTracks();
    void cleanupFreezeState(te::AudioTrack& track);
    void normalizePluginOrder();
    // Audio-flow edges out of a track: its output bus and the buses it sends to.
    std::vector<te::AudioTrack*> downstreamTracks(te::AudioTrack* track) const;
    int auxBusNumberFor(te::AudioTrack& bus);
    te::AudioTrack* busForAuxNumber(int busNumber) const;
    te::AuxSendPlugin* findSend(te::AudioTrack& src, te::AudioTrack& bus) const;
    // In the mix: not disconnected and not sent straight to another output.
    bool feedsMainMix(te::AudioTrack* track) const;
    void performAutosave();
    bool shouldAutosave() const;
    QString autosaveFileId() const;
    // Transport playing without a running audio device: stopped after a
    // short grace period (checked on the end-of-song timer).
    void checkAudioOutput();
    int noOutputTicks_ = 0;
    static constexpr int kNoOutputGraceTicks = 4;   // x 50 ms
    bool autosaveHeld_ = false;
    // Watches the Edit's state for content changes (an untouched Untitled
    // project is not autosaved).
    struct ContentWatcher;
    std::unique_ptr<ContentWatcher> contentWatcher_;
    void watchContent(bool on);

    AudioEngine& audioEngine_;
    // Declared before edit_ so it outlives the edit's looper plugins.
    std::unique_ptr<LooperEngine> looper_;
    std::unique_ptr<te::Edit> edit_;
    juce::File currentFile_;
    std::unordered_set<uint64_t> midiTrackIds_;
    std::map<std::string, QString> inputDisplayNames_;
    // Claimed on the GUI thread (tryClaimRender), or by exportMix itself when
    // the caller did not claim (possibly on a worker thread).
    std::atomic<bool> renderInProgress_ { false };
    int signalBatchDepth_ = 0;
    bool pendingTracksChanged_ = false;
    bool pendingRoutingChanged_ = false;
    bool pendingEditChanged_ = false;
    int undoGroupDepth_ = 0;
    std::atomic<int> renderSessionDepth_ { 0 };   // written on the message thread
    std::unique_ptr<te::Edit::ScopedRenderStatus> renderStatus_;
    bool loopActivationDeferred_ = false;
    bool hasUnsavedChanges_ = false;
    bool engineSuspended_ = false;
    QTimer autosaveTimer_;
    // Song playback stops by itself once the arrangement has nothing left to
    // play (not while looping or recording, nor in an empty project).
    // Only playback that was before the end stops there: playing from a
    // position past the end, or seeking past it while playing, keeps rolling.
    QTimer endOfSongTimer_;
    QElapsedTimer endOfSongClock_;
    double endOfSongLastPos_ = -1.0;   // position at the previous check; -1 when not playing / after seek()
    bool endOfSongArmed_ = false;      // the playhead was before the end since playback started or last seeked
    // How far (s) one check's advance may differ from the time that went by
    // before it counts as a seek rather than playback. Seeks made through
    // seek() are known anyway; this only catches others, and is wide enough
    // that the engine's own position hiccups (graph rebuilds, its 20 ms
    // position updates) never count.
    static constexpr double kEndOfSongSeekTolerance = 1.0;
    void checkEndOfSong();
public:
    // Moves the playhead (a user or tool seek). Use it instead of
    // transport().setPosition() so a seek across the song end, while
    // playing, is never taken for playback reaching it.
    void seek(tracktion::TimePosition position);
    void setStopAtEndOfSong(bool on) { stopAtEndOfSong_ = on; }
    bool stopAtEndOfSong() const { return stopAtEndOfSong_; }
private:
    bool stopAtEndOfSong_ = true;
    QTimer recordWatchTimer_;   // post-roll stop while punch recording
    std::unique_ptr<RecordingListener> recordingListener_;
    struct FreezeState {
        juce::File freezeFile;
        std::vector<te::EditItemID> mutedClipIds;
        std::vector<te::EditItemID> disabledPluginIds;
    };
    std::map<uint64_t, FreezeState> frozenTracks_;
    LoudnessMeter::FileResult lastExportLoudness_;
    QString lastExportError_;
    struct SavedMuteSolo { te::EditItemID id; bool muted; bool soloed; };
    std::vector<SavedMuteSolo> savedMuteSolo_;
};

} // namespace OpenDaw
