#pragma once

#include "AudioDevicePolicy.h"
#include <tracktion_engine/tracktion_engine.h>
#include <QString>
#include <memory>

namespace te = tracktion::engine;

namespace OpenDaw {

class LoudnessTap;
class AudioDeviceController;

class AudioEngine {
public:
    // `storage`: where Tracktion keeps its settings (devices, plugin list).
    // Null = the per-user Settings.xml under the app data folder; the tests
    // pass one in a temporary folder. `behaviour`: null = OpenDaw's, which
    // keeps te::Engine from opening the audio device in its constructor
    // (setDefaultAudioDevice() opens it, once); the tests pass one that also
    // leaves the system device types out.
    explicit AudioEngine(std::unique_ptr<te::PropertyStorage> storage = nullptr,
                         std::unique_ptr<te::EngineBehaviour> behaviour = nullptr);
    ~AudioEngine();

    te::Engine&       engine()       { return *engine_; }
    const te::Engine& engine() const { return *engine_; }

    te::DeviceManager& deviceManager();

    // Opens the audio device (Tracktion's saved setup, JUCE falls back to the
    // default when it fails) and starts device management
    // (AudioDeviceController) the first time.
    void setDefaultAudioDevice();
    // Takes the user's device (QSettings audio/*, else JUCE's saved setup) as
    // the preferred one and makes sure some output runs: the preferred device
    // when it is listed, else a fallback, without overwriting the preference.
    void restoreSavedAudioSettings();

    // Device management; null until setDefaultAudioDevice() (the tests run
    // without a device unless they install a controller over a fake backend).
    AudioDeviceController* audioDevices() const { return devices_.get(); }
    void setAudioDeviceController(std::unique_ptr<AudioDeviceController> controller);
    // The device as OpenDaw reports it (status bar, agent API). Without a
    // controller: read straight from the device manager.
    audiodevice::Status audioDeviceStatus() const;
    // Why playback would be silent right now (no device runs, engine off);
    // empty while a device runs, and always empty without a controller.
    QString audioOutputProblem() const;
    // The engine power button: a closed device is then on purpose.
    void setDevicesSuspended(bool suspended);
    juce::StringArray getAvailableInputDevices() const;
    juce::StringArray getAvailableOutputDevices() const;

    juce::StringArray getAvailableMidiInputDevices() const;
    juce::StringArray getAvailableMidiOutputDevices() const;
    void enableAllMidiInputDevices();

    // Input monitoring ("audio/monitorMode": 0 off, 1 while armed, 2 always)
    // and the recording offset ("audio/recordOffsetMs") from the app settings,
    // applied to every audio input.
    void applyInputSettings();

    // Loudness of what the audio device plays, installed with the device.
    LoudnessTap* loudnessTap() const { return loudnessTap_; }

private:
    audiodevice::Preferred readPreferredDevice();

    std::unique_ptr<te::Engine> engine_;
    LoudnessTap* loudnessTap_ = nullptr;   // owned by the device manager
    // After engine_: destroyed first, it listens to the device manager.
    std::unique_ptr<AudioDeviceController> devices_;
};

} // namespace OpenDaw
