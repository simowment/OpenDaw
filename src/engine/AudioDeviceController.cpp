#include "AudioDeviceController.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QThread>

#include <juce_audio_devices/juce_audio_devices.h>
#include <mutex>

namespace OpenDaw {

using namespace audiodevice;

namespace {

QString deviceKey(const QString& type, const QString& output)
{
    return type + QLatin1Char('|') + output;
}

QString candidateKey(const Candidate& c)
{
    return deviceKey(c.type, c.output) + QLatin1Char('|') + c.input;
}

bool sameStatus(const Status& a, const Status& b)
{
    return a.type == b.type && a.name == b.name && a.running == b.running
        && a.sampleRate == b.sampleRate && a.bufferSize == b.bufferSize
        && a.preferredName == b.preferredName && a.fallback == b.fallback
        && a.suspended == b.suspended && a.message == b.message;
}

bool preferredListed(const QList<TypeDevices>& available, const Preferred& p)
{
    return p.isSet()
        && (isOutputListed(available, p.type, p.output) || isOutputListed(available, {}, p.output));
}

} // namespace

AudioDeviceController::AudioDeviceController(std::unique_ptr<AudioDeviceBackend> backend, QObject* parent)
    : QObject(parent), backend_(std::move(backend)), alive_(std::make_shared<std::atomic<bool>>(true))
{
    debounce_.setSingleShot(true);
    connect(&debounce_, &QTimer::timeout, this, &AudioDeviceController::reevaluate);
    connect(&poll_, &QTimer::timeout, this, &AudioDeviceController::pollHealth);

    std::weak_ptr<std::atomic<bool>> alive = alive_;
    backend_->onChange = [this, alive]() {
        if (auto a = alive.lock(); a && a->load())
            scheduleReevaluate();
    };
}

AudioDeviceController::~AudioDeviceController()
{
    alive_->store(false);
    poll_.stop();
    debounce_.stop();
    backend_.reset();   // detaches from the device manager first
}

void AudioDeviceController::setPreferred(const Preferred& preferred)
{
    preferred_ = preferred;
    failedSignature_.clear();
    preferredFailedSignature_.clear();
    qDebug() << "[audio] preferred output:" << preferred.type << "/" << preferred.output
             << "input:" << preferred.input;
}

void AudioDeviceController::preferCurrentDevice()
{
    const auto cur = backend_->current();
    if (!cur.open || cur.output.isEmpty())
        return;
    Preferred p = preferred_;
    p.type = cur.type;
    p.output = cur.output;
    p.input = cur.input;
    p.sampleRate = cur.sampleRate;
    p.bufferSize = cur.bufferSize;
    setPreferred(p);
    stalled_ = false;
    stalledDevices_.clear();
    updateStatus(backend_->availableDevices());
}

void AudioDeviceController::scheduleReevaluate(int delayMs)
{
    if (QThread::currentThread() == thread()) {
        debounce_.start(delayMs);
        return;
    }
    QMetaObject::invokeMethod(this, [this, delayMs]() { debounce_.start(delayMs); },
                              Qt::QueuedConnection);
}

void AudioDeviceController::setSuspended(bool suspended)
{
    if (suspended_ == suspended)
        return;
    suspended_ = suspended;
    stalled_ = false;
    stallPolls_ = 0;
    updateStatus(backend_->availableDevices());
}

void AudioDeviceController::setPaused(bool paused)
{
    paused_ = std::max(0, paused_ + (paused ? 1 : -1));
    if (paused_ == 0) {
        failedSignature_.clear();
        preferredFailedSignature_.clear();
        scheduleReevaluate(0);
    }
}

void AudioDeviceController::startMonitoring(int pollMs)
{
    poll_.start(pollMs);
}

void AudioDeviceController::stopMonitoring()
{
    poll_.stop();
}

QString AudioDeviceController::listSignature(const QList<TypeDevices>& available) const
{
    QString sig;
    for (const auto& t : available)
        sig += t.type + QLatin1Char('[') + t.outputs.join(QLatin1Char(';')) + QLatin1Char('/')
             + t.inputs.join(QLatin1Char(';')) + QLatin1Char(']');
    return sig;
}

bool AudioDeviceController::tryOpen(const Candidate& c, QStringList& failed)
{
    QElapsedTimer t;
    t.start();
    const QString err = backend_->open(c, preferred_.sampleRate, preferred_.bufferSize, c.preferred);
    const auto cur = backend_->current();
    const bool ok = err.isEmpty() && cur.running && cur.output == c.output;
    qDebug() << "[audio] open" << c.type << "/" << c.output << "input:" << c.input
             << (c.preferred ? "(preferred)" : "(fallback)") << (ok ? "ok" : "FAILED:")
             << (ok ? QString() : (err.isEmpty() ? QStringLiteral("did not start") : err))
             << "in" << t.elapsed() << "ms";
    if (!ok) {
        lastError_ = err.isEmpty() ? QStringLiteral("%1 did not start").arg(c.output) : err;
        failed << candidateKey(c);
        return false;
    }
    stalled_ = false;
    stallPolls_ = 0;
    lastCallbackCount_ = backend_->callbackCount();
    if (c.preferred)
        lastError_.clear();
    return true;
}

void AudioDeviceController::reevaluate()
{
    if (inReevaluate_) {
        scheduleReevaluate();
        return;
    }
    inReevaluate_ = true;
    struct Reset { bool& b; ~Reset() { b = false; } } reset{inReevaluate_};

    const auto available = backend_->availableDevices();
    const QString sig = listSignature(available);
    if (sig != lastSignature_) {
        // A device came or went: everything is worth trying again.
        lastSignature_ = sig;
        failedSignature_.clear();
        preferredFailedSignature_.clear();
        stalledDevices_.clear();
    }
    if (const QString e = backend_->takeDeviceError(); !e.isEmpty()) {
        qWarning() << "[audio] device error:" << e;
        lastError_ = e;
    }

    if (suspended_ || paused_ > 0) {
        updateStatus(available);
        return;
    }

    const bool wasRunning = status_.running;
    const QString wasName = status_.name;
    bool interrupted = false;
    auto interrupt = [&](const QString& reason) {
        if (interrupted || !wasRunning)
            return;
        interrupted = true;
        qWarning() << "[audio]" << reason;
        emit playbackInterrupted(reason);
    };

    auto cur = backend_->current();
    cur.running = cur.running && !stalled_;
    QStringList failed;

    // JUCE replaced the device by itself (its AudioDeviceManager opens the
    // default one when the device in use leaves the list): playback must
    // still stop, as for any other loss, and Tracktion re-attach.
    if (wasRunning && cur.running && !wasName.isEmpty() && cur.output != wasName) {
        interrupt(QStringLiteral("Playback stopped: audio device %1 was lost").arg(wasName));
        emit deviceSwitched(QStringLiteral("Audio: %1 was lost, playing through %2").arg(wasName, cur.output));
    }

    // Back to the user's device as soon as it is listed again (once per
    // device list, so a device that is listed but cannot be opened is not
    // retried on every notification).
    if (shouldSwitchToPreferred(available, preferred_, cur) && preferredFailedSignature_ != sig) {
        const bool wasOnFallback = cur.running;
        bool tried = false, opened = false;
        for (const auto& c : candidates(available, preferred_, stalledDevices_)) {
            if (!c.preferred)
                break;   // the preferred setups come first
            if (!tried)
                interrupt(QStringLiteral("Playback stopped: switching audio to %1").arg(preferred_.output));
            tried = true;
            if (tryOpen(c, failed)) {
                opened = true;
                break;
            }
        }
        if (opened)
            emit deviceSwitched(wasOnFallback
                ? QStringLiteral("Audio: %1 is back, playing through it").arg(preferred_.output)
                : QStringLiteral("Audio: playing through %1").arg(preferred_.output));
        else if (tried)
            preferredFailedSignature_ = sig;
        cur = backend_->current();
        cur.running = cur.running && !stalled_;
    }

    if (!cur.running) {
        interrupt(wasName.isEmpty() ? QStringLiteral("Playback stopped: the audio device stopped")
                                    : QStringLiteral("Playback stopped: audio device %1 was lost").arg(wasName));
        if (failedSignature_ != sig) {
            QStringList exclude = stalledDevices_;
            if (preferredFailedSignature_ == sig && preferred_.isSet()) {
                // Just failed above (or on this same device list): fallbacks only.
                const QString t = preferred_.type.isEmpty() ? typeListingOutput(available, preferred_.output)
                                                            : preferred_.type;
                exclude << deviceKey(t, preferred_.output);
            }
            int attempts = 0;
            bool opened = false;
            for (const auto& c : candidates(available, preferred_, exclude)) {
                if (failed.contains(candidateKey(c)))
                    continue;
                if (++attempts > kMaxAttemptsPerPass)
                    break;
                if (tryOpen(c, failed)) {
                    opened = true;
                    if (c.preferred)
                        emit deviceSwitched(QStringLiteral("Audio: playing through %1").arg(c.output));
                    else
                        emit deviceSwitched(preferred_.isSet()
                            ? QStringLiteral("Audio: %1 unavailable, playing through %2").arg(preferred_.output, c.output)
                            : QStringLiteral("Audio: playing through %1").arg(c.output));
                    break;
                }
            }
            if (!opened) {
                failedSignature_ = sig;
                qWarning() << "[audio] no output device could be opened" << lastError_;
            }
        }
    }

    updateStatus(available);
}

void AudioDeviceController::updateStatus(const QList<TypeDevices>& available)
{
    auto cur = backend_->current();
    cur.running = cur.running && !stalled_;
    Status s = makeStatus(preferred_, cur, suspended_, preferredListed(available, preferred_),
                          cur.running ? QString() : lastError_);
    if (sameStatus(s, status_))
        return;
    status_ = s;
    qDebug() << "[audio] status:" << (s.running ? "running" : "not running") << s.type << "/" << s.name
             << (s.fallback ? "(fallback)" : "") << s.message;
    emit statusChanged();
}

void AudioDeviceController::pollHealth()
{
    if (inReevaluate_ || suspended_ || paused_ > 0)
        return;

    const auto cur = backend_->current();
    if (cur.running && backend_->countsCallbacks()) {
        const quint64 n = backend_->callbackCount();
        if (n != lastCallbackCount_) {
            lastCallbackCount_ = n;
            stallPolls_ = 0;
            if (stalled_) {   // it recovered on its own
                stalled_ = false;
                stalledDevices_.removeAll(deviceKey(cur.type, cur.output));
                reevaluate();
                return;
            }
        } else if (!stalled_ && ++stallPolls_ >= kStallPolls) {
            stallPolls_ = 0;
            stalled_ = true;
            stalledDevices_ << deviceKey(cur.type, cur.output);
            lastError_ = QStringLiteral("%1 stopped responding").arg(cur.output);
            reevaluate();
            return;
        }
    } else {
        stallPolls_ = 0;
    }

    // A change nobody announced.
    const bool running = cur.running && !stalled_;
    if (running != status_.running || (running && cur.output != status_.name)) {
        reevaluate();
        return;
    }

    // Nothing runs: try again now and then (a driver may have been released
    // meanwhile). A fallback that plays is left alone until the device list
    // changes, since trying the preferred device again stops playback.
    if (!status_.running) {
        if (++retryPolls_ >= kRetryPolls) {
            retryPolls_ = 0;
            failedSignature_.clear();
            preferredFailedSignature_.clear();
            reevaluate();
        }
    } else {
        retryPolls_ = 0;
    }
}

// ── JUCE backend ─────────────────────────────────────────────────────────────

namespace {

QString toQ(const juce::String& s) { return QString::fromUtf8(s.toRawUTF8()); }
juce::String toJ(const QString& s) { return juce::String::fromUTF8(s.toUtf8().constData()); }

QStringList toQList(const juce::StringArray& a)
{
    QStringList out;
    for (const auto& s : a)
        out << toQ(s);
    return out;
}

class JuceAudioDeviceBackend final : public AudioDeviceBackend,
                                     private juce::ChangeListener,
                                     private juce::AudioIODeviceCallback {
public:
    explicit JuceAudioDeviceBackend(juce::AudioDeviceManager& adm) : adm_(adm)
    {
        adm_.addChangeListener(this);
        adm_.addAudioCallback(this);
    }

    ~JuceAudioDeviceBackend() override
    {
        adm_.removeAudioCallback(this);
        adm_.removeChangeListener(this);
    }

    QList<TypeDevices> availableDevices() override
    {
        QList<TypeDevices> out;
        for (auto* type : adm_.getAvailableDeviceTypes()) {
            TypeDevices d;
            d.type = toQ(type->getTypeName());
            d.outputs = toQList(type->getDeviceNames(false));
            d.inputs = toQList(type->getDeviceNames(true));
            d.defaultOutput = std::max(0, type->getDefaultDeviceIndex(false));
            d.defaultInput = std::max(0, type->getDefaultDeviceIndex(true));
            out.append(d);
        }
        return out;
    }

    Current current() override
    {
        Current c;
        c.type = toQ(adm_.getCurrentAudioDeviceType());
        if (auto* dev = adm_.getCurrentAudioDevice()) {
            juce::AudioDeviceManager::AudioDeviceSetup setup;
            adm_.getAudioDeviceSetup(setup);
            c.output = toQ(setup.outputDeviceName);
            c.input = toQ(setup.inputDeviceName);
            c.open = dev->isOpen();
            c.running = c.open && dev->isPlaying() && !c.output.isEmpty()
                     && dev->getActiveOutputChannels().countNumberOfSetBits() > 0;
            c.sampleRate = dev->getCurrentSampleRate();
            c.bufferSize = dev->getCurrentBufferSizeSamples();
        }
        return c;
    }

    QString open(const Candidate& cand, double sampleRate, int bufferSize, bool asChosen) override
    {
        const auto type = toJ(cand.type);
        if (adm_.getCurrentAudioDeviceType() != type)
            adm_.setCurrentAudioDeviceType(type, asChosen);

        juce::AudioDeviceManager::AudioDeviceSetup setup;
        adm_.getAudioDeviceSetup(setup);
        const auto out = toJ(cand.output), in = toJ(cand.input);
        // The same setup again (a device that stalled or stopped): close it,
        // or setAudioDeviceSetup would see nothing to change.
        if (setup.outputDeviceName == out && setup.inputDeviceName == in)
            adm_.closeAudioDevice();
        if (setup.outputDeviceName != out || setup.inputDeviceName != in) {
            setup.useDefaultInputChannels = true;
            setup.useDefaultOutputChannels = true;
        }
        setup.outputDeviceName = out;
        setup.inputDeviceName = in;
        if (sampleRate > 0.0) setup.sampleRate = sampleRate;
        if (bufferSize > 0) setup.bufferSize = bufferSize;
        return toQ(adm_.setAudioDeviceSetup(setup, asChosen));
    }

    bool countsCallbacks() const override { return true; }
    quint64 callbackCount() const override { return callbacks_.load(std::memory_order_relaxed); }

    QString takeDeviceError() override
    {
        std::lock_guard<std::mutex> lock(errorMutex_);
        return std::exchange(error_, QString());
    }

private:
    void notify()
    {
        if (onChange)
            onChange();
    }

    void changeListenerCallback(juce::ChangeBroadcaster*) override { notify(); }

    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputs, int numOutputs,
                                          int numSamples, const juce::AudioIODeviceCallbackContext&) override
    {
        // Mixed into the device output by the AudioDeviceManager: add silence.
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                juce::FloatVectorOperations::clear(outputs[ch], numSamples);
        callbacks_.fetch_add(1, std::memory_order_relaxed);
    }

    void audioDeviceAboutToStart(juce::AudioIODevice*) override {}

    void audioDeviceStopped() override { notify(); }

    void audioDeviceError(const juce::String& message) override
    {
        {
            std::lock_guard<std::mutex> lock(errorMutex_);
            error_ = toQ(message);
        }
        notify();
    }

    juce::AudioDeviceManager& adm_;
    std::atomic<quint64> callbacks_ { 0 };
    std::mutex errorMutex_;
    QString error_;
};

} // namespace

std::unique_ptr<AudioDeviceBackend> makeJuceAudioDeviceBackend(juce::AudioDeviceManager& adm)
{
    return std::make_unique<JuceAudioDeviceBackend>(adm);
}

} // namespace OpenDaw
