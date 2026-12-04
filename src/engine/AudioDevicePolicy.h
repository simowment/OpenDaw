#pragma once

// Which audio output device to use, as pure functions over plain data (no
// JUCE device is touched here), so the choice is testable without hardware.
//
// The user's chosen ("preferred") device is remembered even while it is
// missing (a Bluetooth headset that is off): OpenDaw then plays through a
// fallback - the system default output of the same device type, then any
// other output of that type, then the other types - and switches back to the
// preferred device as soon as it is listed again.

#include <QList>
#include <QString>
#include <QStringList>

namespace OpenDaw::audiodevice {

// The devices one driver type ("Windows Audio", "ASIO", ...) lists right now.
struct TypeDevices {
    QString type;
    QStringList outputs;
    int defaultOutput = 0;   // index into outputs (the system default)
    QStringList inputs;
    int defaultInput = 0;
};

// What the user picked (QSettings audio/* or JUCE's saved device setup).
struct Preferred {
    QString type;
    QString output;
    QString input;
    double sampleRate = 0.0;   // 0 = whatever the device uses
    int bufferSize = 0;
    bool isSet() const { return !output.isEmpty(); }
};

// One device setup to try opening.
struct Candidate {
    QString type;
    QString output;
    QString input;             // empty = output only
    bool preferred = false;    // the user's own device (not a fallback)

    bool operator==(const Candidate& o) const
    {
        return type == o.type && output == o.output && input == o.input && preferred == o.preferred;
    }
};

// The device that is open now, as the backend sees it.
struct Current {
    QString type;
    QString output;
    QString input;
    bool open = false;
    bool running = false;      // open and calling back
    double sampleRate = 0.0;
    int bufferSize = 0;
};

// What OpenDaw reports (status bar, transport, agent API).
struct Status {
    QString type;
    QString name;              // the output playing now; empty when none
    bool running = false;
    double sampleRate = 0.0;
    int bufferSize = 0;
    QString preferredName;     // the user's device, also while it is missing
    bool fallback = false;     // running, but not on the preferred device
    bool suspended = false;    // the audio engine was turned off on purpose
    QString message;           // one line for the status bar; empty when all is well
};

const TypeDevices* findType(const QList<TypeDevices>& available, const QString& type);
bool isOutputListed(const QList<TypeDevices>& available, const QString& type, const QString& output);
// Pure name check (no type); for a preferred device saved without a type.
QString typeListingOutput(const QList<TypeDevices>& available, const QString& output);

// The setups to try, best first: the preferred device (only if listed), then
// the preferred type's system default output, its other outputs, then the
// default and other outputs of every other type. Each output is tried with
// the preferred input when that type lists it (else the type's default
// input), then output only. No duplicates; `exclude` outputs ("type|name")
// that just failed are left out.
QList<Candidate> candidates(const QList<TypeDevices>& available, const Preferred& preferred,
                            const QStringList& exclude = {});

// True when the preferred device is listed again but something else (or
// nothing) is open: time to switch back to it.
bool shouldSwitchToPreferred(const QList<TypeDevices>& available, const Preferred& preferred,
                             const Current& current);

// True when `current` is the preferred output (same name; same type when the
// preference names one).
bool isOnPreferred(const Preferred& preferred, const Current& current);

// The status for a state, with its one-line message, e.g.
//   "Audio: Casque (Philips TAH2500) not connected - playing through Haut-parleurs (USB-Audio)"
//   "No audio output device - open Edit > Audio Settings"
// `preferredAvailable`: the preferred device is listed (so it failed to
// open rather than being absent).
Status makeStatus(const Preferred& preferred, const Current& current, bool suspended,
                  bool preferredAvailable, const QString& lastError = {});

// Why Play cannot be heard (the status message); empty while a device runs.
QString playbackProblem(const Status& status);

} // namespace OpenDaw::audiodevice
