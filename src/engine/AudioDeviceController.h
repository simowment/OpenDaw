#pragma once

// Keeps an audio output device running: at startup, when the device in use
// disappears / stops / errors / stalls, and when the user's preferred device
// comes back. The decisions are the pure functions in AudioDevicePolicy.h;
// the devices themselves sit behind AudioDeviceBackend, so tests drive the
// controller with a fake and never touch the machine's audio hardware.
//
// The preferred device is never overwritten by a fallback: fallbacks open
// with treatAsChosenDevice = false, so JUCE's saved setup (Tracktion's
// Settings.xml) and OpenDaw's QSettings keep naming the user's device.

#include "AudioDevicePolicy.h"

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>

namespace juce { class AudioDeviceManager; }

namespace OpenDaw {

class AudioDeviceBackend {
public:
    virtual ~AudioDeviceBackend() = default;

    // Every device type and the devices it lists now. Must be cheap (no
    // device is opened).
    virtual QList<audiodevice::TypeDevices> availableDevices() = 0;
    virtual audiodevice::Current current() = 0;
    // Opens one setup (closing whatever is open). Empty on success, else the
    // error. `asChosen`: also remember it as the user's device.
    virtual QString open(const audiodevice::Candidate& candidate, double sampleRate, int bufferSize,
                         bool asChosen) = 0;
    // Audio callbacks so far, for stall detection; only meaningful when
    // countsCallbacks().
    virtual bool countsCallbacks() const { return false; }
    virtual quint64 callbackCount() const { return 0; }
    // The last error the running device reported (audioDeviceError), if any.
    virtual QString takeDeviceError() { return {}; }

    // Set by the controller: call it when something may have changed (device
    // list, device stopped, device error). Any thread.
    std::function<void()> onChange;
};

class AudioDeviceController : public QObject {
    Q_OBJECT

public:
    explicit AudioDeviceController(std::unique_ptr<AudioDeviceBackend> backend, QObject* parent = nullptr);
    ~AudioDeviceController() override;

    AudioDeviceBackend& backend() { return *backend_; }

    void setPreferred(const audiodevice::Preferred& preferred);
    const audiodevice::Preferred& preferred() const { return preferred_; }
    // The device running now becomes the preferred one (the user picked it in
    // Audio Settings).
    void preferCurrentDevice();

    // Checks the devices now and acts: keeps a running preferred device,
    // switches back to the preferred one when it is listed again, and opens
    // a fallback when nothing runs. Startup calls it once; after that the
    // backend's change notifications and the health poll call it.
    void reevaluate();
    // Coalesces notifications into one reevaluate() on this object's thread.
    // Thread-safe.
    void scheduleReevaluate(int delayMs = 250);

    // The audio engine was turned off on purpose (power button): a closed
    // device is no loss and nothing is reopened until it is turned back on.
    void setSuspended(bool suspended);
    bool isSuspended() const { return suspended_; }
    // While Audio Settings is open: report only, never switch devices (the
    // user is choosing). Resuming re-checks.
    void setPaused(bool paused);
    bool isPaused() const { return paused_ > 0; }

    // Polls for a running device whose callbacks stopped, and retries when
    // nothing runs. Not started by default (tests call pollHealth()).
    void startMonitoring(int pollMs = 500);
    void stopMonitoring();
    void pollHealth();

    audiodevice::Status status() const { return status_; }
    // Why playback cannot be heard right now; empty while a device runs.
    QString playbackProblem() const { return audiodevice::playbackProblem(status_); }

    // Polls (pollHealth) without callbacks before a running device counts as stalled.
    static constexpr int kStallPolls = 3;
    // Polls between retries while no device runs and the device list did not change.
    static constexpr int kRetryPolls = 20;
    // Most setups tried in one pass, so a machine full of dead drivers
    // cannot block the UI for long.
    static constexpr int kMaxAttemptsPerPass = 8;

signals:
    void statusChanged();
    // Playback lost its device (it went away, stopped, stalled, or OpenDaw
    // switched devices under it): the transport must stop. `reason` is a
    // status-bar line.
    void playbackInterrupted(const QString& reason);
    // OpenDaw changed device on its own (fallback, or back to the preferred one).
    void deviceSwitched(const QString& message);

private:
    QString listSignature(const QList<audiodevice::TypeDevices>& available) const;
    bool tryOpen(const audiodevice::Candidate& c, QStringList& failed);
    void updateStatus(const QList<audiodevice::TypeDevices>& available);

    std::unique_ptr<AudioDeviceBackend> backend_;
    std::shared_ptr<std::atomic<bool>> alive_;
    audiodevice::Preferred preferred_;
    audiodevice::Status status_;
    QString lastError_;
    bool suspended_ = false;
    int paused_ = 0;
    bool inReevaluate_ = false;
    bool stalled_ = false;
    quint64 lastCallbackCount_ = 0;
    int stallPolls_ = 0;
    int retryPolls_ = 0;
    QString failedSignature_;      // device list on which every fallback failed
    QString preferredFailedSignature_;   // device list on which the preferred device failed
    QStringList stalledDevices_;   // "type|output" that stalled; skipped until the list changes
    QString lastSignature_;
    QTimer debounce_;
    QTimer poll_;
};

// The real devices: Tracktion's juce::AudioDeviceManager. Listens for its
// change broadcasts (device list changes, a device starting or stopping) and
// adds a silent audio callback that counts callbacks and forwards
// audioDeviceStopped / audioDeviceError.
std::unique_ptr<AudioDeviceBackend> makeJuceAudioDeviceBackend(juce::AudioDeviceManager& adm);

} // namespace OpenDaw
