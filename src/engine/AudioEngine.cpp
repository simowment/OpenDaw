#include "AudioEngine.h"
#include "AudioDeviceController.h"
#include "LoudnessMeter.h"
#include "LooperPlugin.h"
#include "instruments/SoundFontInstrument.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QSettings>

namespace OpenDaw {

namespace {

// te::Engine would initialise the device manager (open the saved device)
// inside its constructor, and setDefaultAudioDevice() then initialised it a
// second time: two device opens at every start. OpenDaw opens it once, in
// setDefaultAudioDevice().
struct OpenDawEngineBehaviour : te::EngineBehaviour {
    bool autoInitialiseDeviceManager() override { return false; }
};

} // namespace

AudioEngine::AudioEngine(std::unique_ptr<te::PropertyStorage> storage,
                         std::unique_ptr<te::EngineBehaviour> behaviour)
{
    if (!storage)
        storage = std::make_unique<te::PropertyStorage>("OpenDaw");
    if (!behaviour)
        behaviour = std::make_unique<OpenDawEngineBehaviour>();
    engine_ = std::make_unique<te::Engine>(std::move(storage), nullptr, std::move(behaviour));
    engine_->getPluginManager().createBuiltInType<LooperPlugin>();
    engine_->getPluginManager().createBuiltInType<SoundFontPlugin>();
}

AudioEngine::~AudioEngine()
{
    devices_.reset();   // detaches from the device manager before the engine goes
}

te::DeviceManager& AudioEngine::deviceManager()
{
    return engine_->getDeviceManager();
}

void AudioEngine::setDefaultAudioDevice()
{
    auto& dm = engine_->getDeviceManager();
    QElapsedTimer timer;
    timer.start();
    // Opens the saved setup; when its device is not listed JUCE fails fast
    // ("No such device") and opens the default device instead.
    dm.initialise(2, 2);
    qDebug() << "[audio] device manager initialised in" << timer.elapsed() << "ms, device:"
             << (dm.deviceManager.getCurrentAudioDevice()
                     ? QString::fromUtf8(dm.deviceManager.getCurrentAudioDevice()->getName().toRawUTF8())
                     : QStringLiteral("(none)"));

    // DeviceManager creates WaveInputDevice/WaveOutputDevice objects
    // asynchronously via triggerAsyncUpdate(). Pump the JUCE message
    // loop now so they exist before the UI enumerates them.
    juce::MessageManager::getInstance()->runDispatchLoopUntil(200);

    auto tap = std::make_unique<LoudnessTap>();
    loudnessTap_ = tap.get();
    dm.setGlobalOutputAudioProcessor(std::move(tap));

    if (!devices_) {
        devices_ = std::make_unique<AudioDeviceController>(makeJuceAudioDeviceBackend(dm.deviceManager));
        devices_->startMonitoring();
    }
}

audiodevice::Preferred AudioEngine::readPreferredDevice()
{
    audiodevice::Preferred p;
    QSettings settings;
    p.type = settings.value("audio/deviceType").toString();
    p.output = settings.value("audio/outputDevice").toString();
    p.sampleRate = settings.value("audio/sampleRate", 0.0).toDouble();
    p.bufferSize = settings.value("audio/bufferSize", 0).toInt();

    // JUCE's own saved setup (Tracktion's Settings.xml): the preference when
    // OpenDaw's settings name none, and the input device in any case. A
    // fallback never rewrites it (opened with treatAsChosenDevice = false).
    auto& adm = engine_->getDeviceManager().deviceManager;
    if (auto xml = adm.createStateXml()) {
        const auto q = [](const juce::String& s) { return QString::fromUtf8(s.toRawUTF8()); };
        const QString xmlType = q(xml->getStringAttribute("deviceType"));
        const QString xmlOut = q(xml->getStringAttribute("audioOutputDeviceName"));
        if (p.output.isEmpty()) {
            p.type = xmlType;
            p.output = xmlOut;
        }
        if (p.output == xmlOut)
            p.input = q(xml->getStringAttribute("audioInputDeviceName"));
        if (p.sampleRate <= 0.0)
            p.sampleRate = xml->getDoubleAttribute("audioDeviceRate", 0.0);
        if (p.bufferSize <= 0)
            p.bufferSize = xml->getIntAttribute("audioDeviceBufferSize", 0);
    }
    return p;
}

void AudioEngine::restoreSavedAudioSettings()
{
    if (!devices_)
        return;
    QElapsedTimer timer;
    timer.start();
    devices_->setPreferred(readPreferredDevice());
    devices_->reevaluate();
    qDebug() << "[audio] device check done in" << timer.elapsed() << "ms";
}

void AudioEngine::setAudioDeviceController(std::unique_ptr<AudioDeviceController> controller)
{
    devices_ = std::move(controller);
}

audiodevice::Status AudioEngine::audioDeviceStatus() const
{
    if (devices_)
        return devices_->status();

    audiodevice::Status s;
    auto& adm = engine_->getDeviceManager().deviceManager;
    if (auto* dev = adm.getCurrentAudioDevice()) {
        s.type = QString::fromUtf8(adm.getCurrentAudioDeviceType().toRawUTF8());
        s.name = QString::fromUtf8(dev->getName().toRawUTF8());
        s.running = dev->isOpen() && dev->isPlaying();
        s.sampleRate = dev->getCurrentSampleRate();
        s.bufferSize = dev->getCurrentBufferSizeSamples();
    }
    return s;
}

QString AudioEngine::audioOutputProblem() const
{
    return devices_ ? devices_->playbackProblem() : QString();
}

void AudioEngine::setDevicesSuspended(bool suspended)
{
    if (devices_)
        devices_->setSuspended(suspended);
}

juce::StringArray AudioEngine::getAvailableInputDevices() const
{
    juce::StringArray result;
    auto& dm = engine_->getDeviceManager();
    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
        if (auto* dev = dm.getWaveInDevice(i))
            result.add(dev->getName());
    return result;
}

juce::StringArray AudioEngine::getAvailableOutputDevices() const
{
    juce::StringArray result;
    auto& dm = engine_->getDeviceManager();
    for (int i = 0; i < dm.getNumWaveOutDevices(); ++i)
        if (auto* dev = dm.getWaveOutDevice(i))
            result.add(dev->getName());
    return result;
}

juce::StringArray AudioEngine::getAvailableMidiInputDevices() const
{
    juce::StringArray result;
    auto& dm = engine_->getDeviceManager();
    for (int i = 0; i < dm.getNumMidiInDevices(); ++i) {
        auto dev = dm.getMidiInDevice(i);
        if (dev)
            result.add(dev->getName());
    }
    return result;
}

juce::StringArray AudioEngine::getAvailableMidiOutputDevices() const
{
    juce::StringArray result;
    auto& dm = engine_->getDeviceManager();
    for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
        if (auto dev = dm.getMidiOutDevice(i))
            result.add(dev->getName());
    return result;
}

void AudioEngine::applyInputSettings()
{
    QSettings settings;
    const int mode = settings.value("audio/monitorMode", 1).toInt();
    const double offsetMs = settings.value("audio/recordOffsetMs", 0.0).toDouble();
    const auto monitor = mode == 0 ? te::InputDevice::MonitorMode::off
                       : mode == 2 ? te::InputDevice::MonitorMode::on
                                   : te::InputDevice::MonitorMode::automatic;

    auto& dm = engine_->getDeviceManager();
    for (int i = 0; i < dm.getNumWaveInDevices(); ++i) {
        if (auto* dev = dm.getWaveInDevice(i)) {
            dev->setMonitorMode(monitor);
            dev->setRecordAdjustmentMs(offsetMs);
        }
    }
}

void AudioEngine::enableAllMidiInputDevices()
{
    auto& dm = engine_->getDeviceManager();
    for (int i = 0; i < dm.getNumMidiInDevices(); ++i) {
        auto dev = dm.getMidiInDevice(i);
        if (dev)
            dev->setEnabled(true);
    }
}

} // namespace OpenDaw
