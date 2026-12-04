// Audio device handling without audio hardware: the device-choice policy
// (pure functions), AudioDeviceController over a fake backend (fallback when
// the saved device is missing, switching back when it returns, loss, stalls,
// failures, nothing available, engine off, Audio Settings open), the
// transport stopping when the device goes away (and Play being refused),
// get_transport_state's audio_device, and autosave held during recovery /
// skipped for an untouched Untitled project.
//
// Nothing here opens, closes or reconfigures a real device: the controller
// only ever sees FakeBackend, and the harness's Tracktion settings live in
// its temporary folder.

#include "TestHarness.h"

#include "engine/AudioDeviceController.h"
#include "engine/AudioDevicePolicy.h"
#include "engine/EditManager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QtTest>

using namespace OpenDaw;
using namespace OpenDaw::audiodevice;
using OpenDaw::Test::harness;
using OpenDaw::Test::TestHarness;

namespace {

const QString kWasapi = QStringLiteral("Windows Audio");
const QString kDirect = QStringLiteral("DirectSound");
const QString kHeadset = QStringLiteral("Casque (Philips TAH2500)");
const QString kSpeakers = QStringLiteral("Haut-parleurs (USB-Audio)");
const QString kFx = QStringLiteral("FxSound Speakers");
const QString kHdmi = QStringLiteral("LG HDR 4K (NVIDIA High Definition Audio)");
const QString kMic = QStringLiteral("Microphone (USB-Audio)");

TypeDevices wasapi(QStringList outputs, int defaultOutput = 0)
{
    TypeDevices t;
    t.type = kWasapi;
    t.outputs = outputs;
    t.defaultOutput = defaultOutput;
    t.inputs = {kMic};
    return t;
}

Preferred headsetPreferred()
{
    Preferred p;
    p.type = kWasapi;
    p.output = kHeadset;
    p.input = kMic;
    p.sampleRate = 48000.0;
    p.bufferSize = 480;
    return p;
}

struct OpenCall {
    Candidate candidate;
    bool asChosen = false;
};

// Stands in for the machine's devices.
class FakeBackend : public AudioDeviceBackend {
public:
    QList<TypeDevices> devices;
    Current cur;
    QStringList failing;        // outputs that are listed but will not open
    QList<OpenCall> opens;
    bool counts = false;
    quint64 callbacks = 0;
    QString pendingError;

    QList<TypeDevices> availableDevices() override { return devices; }
    Current current() override { return cur; }

    QString open(const Candidate& c, double sampleRate, int bufferSize, bool asChosen) override
    {
        opens.append({c, asChosen});
        cur = Current{};   // whatever was open is closed first, as JUCE does
        cur.type = c.type;
        if (!isOutputListed(devices, c.type, c.output))
            return QStringLiteral("No such device: ") + c.output;
        if (failing.contains(c.output))
            return QStringLiteral("Can't open the audio device!");
        cur.output = c.output;
        cur.input = c.input;
        cur.open = cur.running = true;
        cur.sampleRate = sampleRate > 0 ? sampleRate : 44100.0;
        cur.bufferSize = bufferSize > 0 ? bufferSize : 512;
        return {};
    }

    bool countsCallbacks() const override { return counts; }
    quint64 callbackCount() const override { return callbacks; }
    QString takeDeviceError() override { return std::exchange(pendingError, QString()); }

    void runOn(const QString& output)
    {
        cur = Current{};
        cur.type = kWasapi;
        cur.output = output;
        cur.input = kMic;
        cur.open = cur.running = true;
        cur.sampleRate = 48000.0;
        cur.bufferSize = 480;
    }
    void loseDevice() { cur = Current{}; cur.type = kWasapi; }
    void removeOutput(const QString& o) { devices[0].outputs.removeAll(o); }
    void addOutput(const QString& o) { devices[0].outputs.append(o); }
};

struct Rig {
    FakeBackend* backend = nullptr;
    std::unique_ptr<AudioDeviceController> controller;

    explicit Rig(QList<TypeDevices> devices, const Preferred& preferred = headsetPreferred())
    {
        auto b = std::make_unique<FakeBackend>();
        backend = b.get();
        backend->devices = std::move(devices);
        controller = std::make_unique<AudioDeviceController>(std::move(b));
        controller->setPreferred(preferred);
    }
};

QString untitledAutosavePath()
{
    const QString id = QString(QCryptographicHash::hash(QByteArrayLiteral("untitled"),
                                                        QCryptographicHash::Md5).toHex());
    return EditManager::autosaveDir() + QStringLiteral("/") + id + QStringLiteral(".tracktionedit");
}

} // namespace

class TestAudioDevices : public QObject {
    Q_OBJECT

private slots:
    void cleanup()
    {
        // Never leave a fake controller in the shared engine, nor a stopped
        // transport claim.
        harness().audioEngine().setAudioDeviceController(nullptr);
        auto& em = harness().editManager();
        em.setAutosaveHeld(false);
        if (em.edit() && em.transport().isPlaying())
            em.transport().stop(false, false);
    }

    // ── Policy (pure) ───────────────────────────────────────────────────────

    void policySavedPresentComesFirst()
    {
        const QList<TypeDevices> avail{wasapi({kSpeakers, kHeadset, kFx})};
        const auto c = candidates(avail, headsetPreferred());
        QVERIFY(c.size() >= 3);
        QCOMPARE(c[0], (Candidate{kWasapi, kHeadset, kMic, true}));
        QCOMPARE(c[1], (Candidate{kWasapi, kHeadset, QString(), true}));   // output only, still preferred
        QCOMPARE(c[2], (Candidate{kWasapi, kSpeakers, kMic, false}));      // then the system default
        // The preferred device never comes back as a plain fallback.
        for (int i = 2; i < c.size(); ++i)
            QVERIFY(c[i].output != kHeadset);
    }

    void policySavedMissingUsesDefault()
    {
        // The default output is the second one.
        const QList<TypeDevices> avail{wasapi({kHdmi, kSpeakers, kFx}, 1)};
        const auto c = candidates(avail, headsetPreferred());
        QVERIFY(!c.isEmpty());
        QCOMPARE(c[0], (Candidate{kWasapi, kSpeakers, kMic, false}));
        for (const auto& x : c)
            QVERIFY(!x.preferred);
        QStringList outputs;
        for (const auto& x : c)
            if (!outputs.contains(x.output)) outputs << x.output;
        QCOMPARE(outputs, (QStringList{kSpeakers, kHdmi, kFx}));
    }

    void policyDefaultMissingUsesFirstAvailable()
    {
        // A default index that no longer exists, and a second type after it.
        TypeDevices ds;
        ds.type = kDirect;
        ds.outputs = {QStringLiteral("Primary Sound Driver")};
        const QList<TypeDevices> avail{wasapi({kFx, kHdmi}, 7), ds};
        const auto c = candidates(avail, headsetPreferred());
        QVERIFY(!c.isEmpty());
        QCOMPARE(c[0].output, kFx);
        QCOMPARE(c.last().type, kDirect);   // other types last

        // The preferred type is gone entirely: the other types still serve.
        const auto c2 = candidates({ds}, headsetPreferred());
        QVERIFY(!c2.isEmpty());
        QCOMPARE(c2[0].output, QStringLiteral("Primary Sound Driver"));
        QCOMPARE(c2[0].input, QString());   // that type lists no input
    }

    void policyPreferredUnderAnotherType()
    {
        TypeDevices asio;
        asio.type = QStringLiteral("ASIO");
        asio.outputs = {kHeadset};
        Preferred p = headsetPreferred();
        p.type = QStringLiteral("Gone Driver");
        const auto c = candidates({wasapi({kSpeakers}), asio}, p);
        QVERIFY(!c.isEmpty());
        QCOMPARE(c[0].type, QStringLiteral("ASIO"));
        QCOMPARE(c[0].output, kHeadset);
        QVERIFY(c[0].preferred);
    }

    void policyExcludeAndNothingAvailable()
    {
        const auto c = candidates({wasapi({kSpeakers, kFx})}, headsetPreferred(),
                                  {kWasapi + QStringLiteral("|") + kSpeakers});
        for (const auto& x : c)
            QVERIFY(x.output != kSpeakers);
        QVERIFY(!c.isEmpty());

        QVERIFY(candidates({}, headsetPreferred()).isEmpty());
        QVERIFY(candidates({wasapi({})}, headsetPreferred()).isEmpty());

        const Status none = makeStatus(headsetPreferred(), Current{}, false, false);
        QVERIFY(!none.running);
        QVERIFY(!none.fallback);
        QCOMPARE(none.preferredName, kHeadset);
        QVERIFY2(none.message.contains(kHeadset) && none.message.contains(QStringLiteral("not connected")),
                 qPrintable(none.message));
        QVERIFY(none.message.contains(QStringLiteral("Audio Settings")));
        QCOMPARE(playbackProblem(none), none.message);

        const Status noPref = makeStatus(Preferred{}, Current{}, false, false, QStringLiteral("Can't open\nmore"));
        QVERIFY(noPref.message.startsWith(QStringLiteral("No audio output device (Can't open)")));
    }

    void policySwitchBackDecision()
    {
        const Preferred p = headsetPreferred();
        Current onSpeakers;
        onSpeakers.type = kWasapi;
        onSpeakers.output = kSpeakers;
        onSpeakers.open = onSpeakers.running = true;
        Current onHeadset = onSpeakers;
        onHeadset.output = kHeadset;

        QVERIFY(!shouldSwitchToPreferred({wasapi({kSpeakers})}, p, onSpeakers));          // still missing
        QVERIFY(shouldSwitchToPreferred({wasapi({kSpeakers, kHeadset})}, p, onSpeakers)); // it is back
        QVERIFY(!shouldSwitchToPreferred({wasapi({kSpeakers, kHeadset})}, p, onHeadset)); // already on it
        Current headsetDead = onHeadset;
        headsetDead.running = false;
        QVERIFY(shouldSwitchToPreferred({wasapi({kSpeakers, kHeadset})}, p, headsetDead));
        QVERIFY(!shouldSwitchToPreferred({wasapi({kSpeakers, kHeadset})}, Preferred{}, onSpeakers));
    }

    void policyStatusMessages()
    {
        Current onSpeakers;
        onSpeakers.type = kWasapi;
        onSpeakers.output = kSpeakers;
        onSpeakers.open = onSpeakers.running = true;
        onSpeakers.sampleRate = 48000;
        onSpeakers.bufferSize = 480;

        const Status fb = makeStatus(headsetPreferred(), onSpeakers, false, false);
        QVERIFY(fb.running);
        QVERIFY(fb.fallback);
        QCOMPARE(fb.name, kSpeakers);
        QCOMPARE(fb.message, QStringLiteral("Audio: Casque (Philips TAH2500) not connected ")
                                 + QChar(0x2014) + QStringLiteral(" playing through Haut-parleurs (USB-Audio)"));
        QVERIFY(playbackProblem(fb).isEmpty());   // it plays, just elsewhere

        const Status failedOpen = makeStatus(headsetPreferred(), onSpeakers, false, true);
        QVERIFY(failedOpen.message.contains(QStringLiteral("could not be opened")));

        Current onHeadset = onSpeakers;
        onHeadset.output = kHeadset;
        const Status good = makeStatus(headsetPreferred(), onHeadset, false, true);
        QVERIFY(good.running && !good.fallback && good.message.isEmpty());

        const Status off = makeStatus(headsetPreferred(), Current{}, true, true);
        QVERIFY(off.suspended && !off.running);
        QVERIFY(playbackProblem(off).contains(QStringLiteral("engine is off")));
    }

    // ── Controller over a fake backend ──────────────────────────────────────

    void startupFallsBackWithoutTouchingThePreference()
    {
        Rig rig({wasapi({kHdmi, kSpeakers, kFx}, 1)});
        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);
        rig.controller->reevaluate();

        QCOMPARE(rig.backend->opens.size(), 1);   // the missing headset is never opened
        QCOMPARE(rig.backend->opens[0].candidate.output, kSpeakers);
        QVERIFY(!rig.backend->opens[0].asChosen);   // a fallback is not saved as the user's device
        QCOMPARE(rig.controller->preferred().output, kHeadset);
        const auto st = rig.controller->status();
        QVERIFY(st.running && st.fallback);
        QCOMPARE(st.preferredName, kHeadset);
        QVERIFY(st.message.contains(QStringLiteral("not connected")));
        QVERIFY(rig.controller->playbackProblem().isEmpty());
        QCOMPARE(interrupted.count(), 0);   // nothing was playing

        // Nothing changes: nothing is reopened.
        rig.controller->reevaluate();
        rig.controller->pollHealth();
        QCOMPARE(rig.backend->opens.size(), 1);
    }

    void startupKeepsARunningDevice()
    {
        // JUCE already fell back by itself while initialising.
        Rig rig({wasapi({kSpeakers, kFx})});
        rig.backend->runOn(kSpeakers);
        rig.controller->reevaluate();
        QCOMPARE(rig.backend->opens.size(), 0);
        QVERIFY(rig.controller->status().fallback);

        // Running on the preferred device: nothing to do, no message.
        Rig good({wasapi({kSpeakers, kHeadset})});
        good.backend->runOn(kHeadset);
        good.controller->reevaluate();
        QCOMPARE(good.backend->opens.size(), 0);
        QVERIFY(good.controller->status().running && !good.controller->status().fallback);
        QVERIFY(good.controller->status().message.isEmpty());
    }

    void switchesBackWhenThePreferredDeviceReturns()
    {
        Rig rig({wasapi({kSpeakers, kFx})});
        rig.controller->reevaluate();
        QVERIFY(rig.controller->status().fallback);

        QSignalSpy switched(rig.controller.get(), &AudioDeviceController::deviceSwitched);
        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);
        QSignalSpy changed(rig.controller.get(), &AudioDeviceController::statusChanged);

        // The headset reconnects: the backend announces a change (as JUCE's
        // AudioDeviceManager broadcasts on a device list change).
        rig.backend->addOutput(kHeadset);
        rig.backend->onChange();
        QTRY_VERIFY_WITH_TIMEOUT(rig.backend->opens.size() == 2, 3000);

        QCOMPARE(rig.backend->opens.last().candidate.output, kHeadset);
        QCOMPARE(rig.backend->opens.last().candidate.input, kMic);
        QVERIFY(rig.backend->opens.last().asChosen);
        const auto st = rig.controller->status();
        QVERIFY(st.running && !st.fallback);
        QCOMPARE(st.name, kHeadset);
        QCOMPARE(st.sampleRate, 48000.0);
        QCOMPARE(st.bufferSize, 480);
        QCOMPARE(switched.count(), 1);
        QVERIFY(switched.at(0).at(0).toString().contains(QStringLiteral("is back")));
        QCOMPARE(interrupted.count(), 1);   // the transport must stop for the switch
        QVERIFY(changed.count() >= 1);
    }

    void deviceLostMidSessionFallsBack()
    {
        Rig rig({wasapi({kSpeakers, kHeadset})});
        rig.backend->runOn(kHeadset);
        rig.controller->reevaluate();
        QVERIFY(rig.controller->status().running && !rig.controller->status().fallback);

        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);
        rig.backend->removeOutput(kHeadset);
        rig.backend->loseDevice();
        rig.backend->onChange();
        QTRY_VERIFY_WITH_TIMEOUT(rig.controller->status().name == kSpeakers, 3000);

        QCOMPARE(interrupted.count(), 1);
        QVERIFY(interrupted.at(0).at(0).toString().contains(kHeadset));
        QCOMPARE(rig.controller->status().name, kSpeakers);
        QVERIFY(rig.controller->status().fallback);
        QCOMPARE(rig.controller->preferred().output, kHeadset);   // still the user's device
    }

    void deviceReplacedUnderneathStillStopsPlayback()
    {
        // JUCE's AudioDeviceManager opens the default output by itself when
        // the device in use leaves the list; the controller finds a running
        // device it did not open.
        Rig rig({wasapi({kSpeakers, kHeadset})});
        rig.backend->runOn(kHeadset);
        rig.controller->reevaluate();
        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);
        QSignalSpy switched(rig.controller.get(), &AudioDeviceController::deviceSwitched);

        rig.backend->removeOutput(kHeadset);
        rig.backend->runOn(kSpeakers);
        rig.controller->pollHealth();   // also without a change notification

        QCOMPARE(interrupted.count(), 1);
        QVERIFY(interrupted.at(0).at(0).toString().contains(kHeadset));
        QCOMPARE(switched.count(), 1);   // so Tracktion re-attaches
        QCOMPARE(rig.backend->opens.size(), 0);   // kept, not reopened
        QVERIFY(rig.controller->status().fallback);
        QCOMPARE(rig.controller->status().name, kSpeakers);
    }

    void deviceErrorWithoutListChange()
    {
        // The device reports an error and stops; nothing broadcasts a list
        // change. The health poll notices it.
        Rig rig({wasapi({kSpeakers, kHeadset})});
        rig.backend->runOn(kHeadset);
        rig.controller->reevaluate();
        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);

        rig.backend->pendingError = QStringLiteral("AUDCLNT_E_DEVICE_INVALIDATED");
        rig.backend->cur.running = false;
        rig.controller->pollHealth();
        QCOMPARE(interrupted.count(), 1);
        // Reopened: the preferred device is still listed.
        QVERIFY(rig.controller->status().running);
        QCOMPARE(rig.backend->opens.last().candidate.output, kHeadset);
    }

    void preferredThatWillNotOpenIsNotRetriedInALoop()
    {
        Rig rig({wasapi({kSpeakers, kHeadset})});
        rig.backend->failing = {kHeadset};
        rig.controller->reevaluate();

        const auto st = rig.controller->status();
        QVERIFY(st.running && st.fallback);
        QCOMPARE(st.name, kSpeakers);
        QVERIFY2(st.message.contains(QStringLiteral("could not be opened")), qPrintable(st.message));
        const int opens = rig.backend->opens.size();
        QCOMPARE(opens, 3);   // headset+mic, headset alone, then speakers

        // Its own notifications (and polls) do not retry it while the list is
        // unchanged and the fallback plays.
        for (int i = 0; i < AudioDeviceController::kRetryPolls + 2; ++i)
            rig.controller->pollHealth();
        rig.controller->reevaluate();
        QCOMPARE(rig.backend->opens.size(), opens);

        // The list changes: worth another try.
        rig.backend->failing.clear();
        rig.backend->addOutput(kFx);
        rig.controller->reevaluate();
        QCOMPARE(rig.controller->status().name, kHeadset);
        QVERIFY(!rig.controller->status().fallback);
    }

    void nothingAvailable()
    {
        Rig rig({wasapi({})});
        QSignalSpy changed(rig.controller.get(), &AudioDeviceController::statusChanged);
        rig.controller->reevaluate();
        QCOMPARE(rig.backend->opens.size(), 0);
        const auto st = rig.controller->status();
        QVERIFY(!st.running);
        QVERIFY(st.name.isEmpty());
        QVERIFY(st.message.contains(QStringLiteral("No audio output")));
        QVERIFY(!rig.controller->playbackProblem().isEmpty());
        QCOMPARE(changed.count(), 1);

        // All listed devices fail: tried once, then left alone until the
        // list changes or the retry interval passes.
        Rig dead({wasapi({kSpeakers, kFx})});
        dead.backend->failing = {kSpeakers, kFx};
        dead.controller->reevaluate();
        const int tried = dead.backend->opens.size();
        QVERIFY(tried > 0 && tried <= AudioDeviceController::kMaxAttemptsPerPass);
        QVERIFY(!dead.controller->status().running);
        dead.controller->reevaluate();
        QCOMPARE(dead.backend->opens.size(), tried);
        for (int i = 0; i < AudioDeviceController::kRetryPolls; ++i)
            dead.controller->pollHealth();
        QCOMPARE(dead.backend->opens.size(), 2 * tried);   // one retry
    }

    void stalledDeviceIsReplaced()
    {
        Rig rig({wasapi({kSpeakers, kHeadset})});
        rig.backend->counts = true;
        rig.backend->runOn(kHeadset);
        rig.controller->reevaluate();
        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);

        // Callbacks flow: fine.
        for (int i = 0; i < 5; ++i) {
            rig.backend->callbacks += 100;
            rig.controller->pollHealth();
        }
        QCOMPARE(interrupted.count(), 0);

        // They stop while the device still claims to play.
        for (int i = 0; i < AudioDeviceController::kStallPolls; ++i)
            rig.controller->pollHealth();
        QCOMPARE(interrupted.count(), 1);
        QVERIFY(rig.controller->status().running);
        QCOMPARE(rig.controller->status().name, kSpeakers);   // the stalled one is skipped
    }

    void suspendedAndPaused()
    {
        Rig rig({wasapi({kSpeakers, kHeadset})});
        rig.backend->runOn(kHeadset);
        rig.controller->reevaluate();
        QSignalSpy interrupted(rig.controller.get(), &AudioDeviceController::playbackInterrupted);

        // Engine power off: the device closes on purpose.
        rig.controller->setSuspended(true);
        rig.backend->loseDevice();
        rig.controller->reevaluate();
        rig.controller->pollHealth();
        QCOMPARE(rig.backend->opens.size(), 0);
        QCOMPARE(interrupted.count(), 0);
        QVERIFY(rig.controller->status().suspended);
        QVERIFY(rig.controller->playbackProblem().contains(QStringLiteral("engine is off")));
        rig.controller->setSuspended(false);
        rig.controller->reevaluate();
        QVERIFY(rig.controller->status().running);

        // Audio Settings open: nothing switches under the user.
        rig.controller->setPaused(true);
        rig.backend->loseDevice();
        rig.controller->reevaluate();
        const int opens = rig.backend->opens.size();
        QVERIFY(!rig.controller->status().running);
        rig.backend->runOn(kSpeakers);   // the user picks the speakers
        rig.controller->preferCurrentDevice();
        QCOMPARE(rig.controller->preferred().output, kSpeakers);
        rig.controller->setPaused(false);
        QTest::qWait(50);
        QCOMPARE(rig.backend->opens.size(), opens);   // the new choice is kept
        QVERIFY(!rig.controller->status().fallback);
    }

    // ── Transport and agent API ─────────────────────────────────────────────

    void transportStopsWhenTheDeviceGoesAway()
    {
        auto& em = harness().editManager();
        auto& ae = harness().audioEngine();
        auto b = std::make_unique<FakeBackend>();
        FakeBackend* backend = b.get();
        backend->devices = {wasapi({kSpeakers, kHeadset})};
        backend->runOn(kHeadset);
        auto controller = std::make_unique<AudioDeviceController>(std::move(b));
        AudioDeviceController* c = controller.get();
        c->setPreferred(headsetPreferred());
        c->reevaluate();
        ae.setAudioDeviceController(std::move(controller));
        em.watchAudioDevices(c);
        QVERIFY(em.audioOutputProblem().isEmpty());

        QSignalSpy blocked(&em, &EditManager::playbackBlocked);
        auto& transport = em.transport();
        transport.play(false);
        QTRY_VERIFY_WITH_TIMEOUT(transport.isPlaying(), 2000);

        // The headset disappears mid-playback: stopped, not left "playing".
        backend->removeOutput(kHeadset);
        backend->loseDevice();
        c->reevaluate();
        QVERIFY(!transport.isPlaying());
        QVERIFY(blocked.count() >= 1);
        QVERIFY(blocked.at(0).at(0).toString().contains(kHeadset));
        QVERIFY(c->status().running);   // the speakers took over
        QVERIFY(em.audioOutputProblem().isEmpty());

        // Now nothing at all: Play through the agent is refused with the reason...
        backend->devices = {wasapi({})};
        backend->loseDevice();
        c->reevaluate();
        QVERIFY(!c->status().running);
        QVERIFY(!em.audioOutputProblem().isEmpty());
        const QJsonObject r = harness().call(QStringLiteral("play"));
        QVERIFY(harness().lastCallFailed());
        QCOMPARE(TestHarness::errorCode(r), QStringLiteral("CONFLICT"));
        QVERIFY2(harness().lastCallText().contains(QStringLiteral("No audio output")), qPrintable(harness().lastCallText()));
        QVERIFY(!transport.isPlaying());

        // ...and playback started some other way is stopped by the watchdog.
        blocked.clear();
        transport.play(false);
        QTRY_VERIFY_WITH_TIMEOUT(!transport.isPlaying() && blocked.count() >= 1, 3000);
    }

    void playbackIsReattachedAfterADeviceSwitch()
    {
        auto& em = harness().editManager();
        auto& ae = harness().audioEngine();
        auto b = std::make_unique<FakeBackend>();
        FakeBackend* backend = b.get();
        backend->devices = {wasapi({kSpeakers, kHeadset})};
        backend->runOn(kHeadset);
        auto controller = std::make_unique<AudioDeviceController>(std::move(b));
        AudioDeviceController* c = controller.get();
        c->setPreferred(headsetPreferred());
        c->reevaluate();
        ae.setAudioDeviceController(std::move(controller));
        em.watchAudioDevices(c);

        // The old device took the Edit's playback context with it.
        auto& transport = em.transport();
        transport.freePlaybackContext();
        TestHarness::pump(100);
        QVERIFY(transport.getCurrentPlaybackContext() == nullptr);

        backend->removeOutput(kHeadset);
        backend->loseDevice();
        c->reevaluate();
        QCOMPARE(c->status().name, kSpeakers);
        QTRY_VERIFY_WITH_TIMEOUT(transport.getCurrentPlaybackContext() != nullptr, 2000);
    }

    void transportStateReportsTheAudioDevice()
    {
        // Without device management (the harness default): the device
        // manager's own device, here the harness's virtual output.
        QJsonObject st = harness().call(QStringLiteral("get_transport_state"));
        QVERIFY2(!harness().lastCallFailed(), qPrintable(harness().lastCallText()));
        QVERIFY(st.value("audio_device").isObject());
        QJsonObject dev = st.value("audio_device").toObject();
        for (const char* k : {"type", "name", "running", "sample_rate", "buffer_size",
                              "preferred_name", "fallback", "suspended", "message"})
            QVERIFY2(dev.contains(QLatin1String(k)), k);
        const QString dump = QString::fromUtf8(QJsonDocument(dev).toJson(QJsonDocument::Compact));
        QVERIFY2(dev.value("running").toBool(), qPrintable(dump));
        QCOMPARE(dev.value("name").toString(), QStringLiteral("OpenDaw Test Output"));
        QCOMPARE(dev.value("type").toString(), QStringLiteral("OpenDaw Virtual"));
        QCOMPARE(dev.value("fallback").toBool(), false);
        QVERIFY(dev.value("sample_rate").toDouble() > 0.0);

        // On a fallback.
        auto b = std::make_unique<FakeBackend>();
        b->devices = {wasapi({kSpeakers})};
        auto controller = std::make_unique<AudioDeviceController>(std::move(b));
        controller->setPreferred(headsetPreferred());
        controller->reevaluate();
        harness().audioEngine().setAudioDeviceController(std::move(controller));

        st = harness().call(QStringLiteral("get_transport_state"));
        QVERIFY2(!harness().lastCallFailed(), qPrintable(harness().lastCallText()));
        dev = st.value("audio_device").toObject();
        QCOMPARE(dev.value("type").toString(), kWasapi);
        QCOMPARE(dev.value("name").toString(), kSpeakers);
        QCOMPARE(dev.value("running").toBool(), true);
        QCOMPARE(dev.value("sample_rate").toDouble(), 48000.0);
        QCOMPARE(dev.value("buffer_size").toInt(), 480);
        QCOMPARE(dev.value("preferred_name").toString(), kHeadset);
        QCOMPARE(dev.value("fallback").toBool(), true);
        QCOMPARE(dev.value("suspended").toBool(), false);
        QVERIFY(dev.value("message").toString().contains(QStringLiteral("not connected")));
        QCOMPARE(st.value("playing").toBool(), false);
    }

    // ── Autosave and recovery ───────────────────────────────────────────────

    void untouchedUntitledProjectIsNotAutosaved()
    {
        harness().resetProject();
        auto& em = harness().editManager();
        // Let the engine settle: it writes the transport position (even into
        // the undo history) on its own; that is no change to the project.
        TestHarness::pump(200);
        QFile::remove(untitledAutosavePath());
        QVERIFY(em.currentFile() == juce::File());
        QVERIFY(!em.hasUnsavedChanges());

        QVERIFY(!em.autosaveNow());
        QVERIFY(!QFile::exists(untitledAutosavePath()));

        // Moving the playhead is not a change either.
        em.seek(tracktion::TimePosition::fromSeconds(3.0));
        TestHarness::pump(50);
        QVERIFY(!em.autosaveNow());
        QVERIFY(!QFile::exists(untitledAutosavePath()));
    }

    void noAutosaveWhileRecoveryIsUnresolved()
    {
        harness().resetProject();
        auto& em = harness().editManager();
        QFile::remove(untitledAutosavePath());

        harness().call(QStringLiteral("set_tempo"), QJsonObject{{"bpm", 133.0}});
        QVERIFY2(!harness().lastCallFailed(), qPrintable(harness().lastCallText()));

        // The recovery dialog is up: nothing is written.
        em.setAutosaveHeld(true);
        QVERIFY(em.autosaveHeld());
        QVERIFY(!em.autosaveNow());
        QVERIFY(!QFile::exists(untitledAutosavePath()));

        // Resolved: a touched project is autosaved again.
        em.setAutosaveHeld(false);
        QVERIFY(em.autosaveNow());
        QVERIFY(QFile::exists(untitledAutosavePath()));

        em.clearAutosave();
        QVERIFY(!QFile::exists(untitledAutosavePath()));
        harness().resetProject();
    }
};

OD_REGISTER_TEST(TestAudioDevices)
#include "tst_AudioDevices.moc"
