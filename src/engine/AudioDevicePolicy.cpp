#include "AudioDevicePolicy.h"

#include <QSet>

namespace OpenDaw::audiodevice {

namespace {

QString key(const QString& type, const QString& output)
{
    return type + QLatin1Char('|') + output;
}

const QString& dash()
{
    static const QString d = QStringLiteral(" ") + QChar(0x2014) + QStringLiteral(" ");
    return d;
}

} // namespace

const TypeDevices* findType(const QList<TypeDevices>& available, const QString& type)
{
    for (const auto& t : available)
        if (t.type == type)
            return &t;
    return nullptr;
}

bool isOutputListed(const QList<TypeDevices>& available, const QString& type, const QString& output)
{
    if (output.isEmpty())
        return false;
    if (type.isEmpty())
        return !typeListingOutput(available, output).isEmpty();
    const auto* t = findType(available, type);
    return t && t->outputs.contains(output);
}

QString typeListingOutput(const QList<TypeDevices>& available, const QString& output)
{
    for (const auto& t : available)
        if (t.outputs.contains(output))
            return t.type;
    return {};
}

QList<Candidate> candidates(const QList<TypeDevices>& available, const Preferred& preferred,
                            const QStringList& exclude)
{
    QList<Candidate> out;
    QSet<QString> seen;
    const QSet<QString> excluded(exclude.begin(), exclude.end());

    auto inputFor = [&](const TypeDevices& t) -> QString {
        if (!preferred.input.isEmpty() && t.inputs.contains(preferred.input))
            return preferred.input;
        if (t.defaultInput >= 0 && t.defaultInput < t.inputs.size())
            return t.inputs.at(t.defaultInput);
        return t.inputs.isEmpty() ? QString() : t.inputs.first();
    };

    auto add = [&](const TypeDevices& t, const QString& output, bool isPreferred) {
        if (output.isEmpty() || excluded.contains(key(t.type, output)))
            return;
        const QString in = inputFor(t);
        for (const QString& input : {in, QString()}) {
            const QString k = key(t.type, output) + QLatin1Char('|') + input;
            if (seen.contains(k))
                continue;
            seen.insert(k);
            out.append(Candidate{t.type, output, input, isPreferred});
            if (input.isEmpty())
                break;
        }
    };

    auto addType = [&](const TypeDevices& t) {
        if (t.defaultOutput >= 0 && t.defaultOutput < t.outputs.size())
            add(t, t.outputs.at(t.defaultOutput), false);
        for (const auto& o : t.outputs)
            add(t, o, false);
    };

    // The preferred device's type: the one it names, else the one listing it.
    QString prefType = preferred.type;
    if (prefType.isEmpty() || !findType(available, prefType))
        if (const QString listing = typeListingOutput(available, preferred.output); !listing.isEmpty())
            prefType = listing;

    if (preferred.isSet() && isOutputListed(available, prefType, preferred.output))
        if (const auto* t = findType(available, prefType))
            add(*t, preferred.output, true);

    // Outputs of the preferred type that are the preferred device itself were
    // added above (as "preferred"); the dedupe keeps them from coming back as
    // plain fallbacks.
    if (const auto* t = findType(available, prefType))
        addType(*t);
    for (const auto& t : available)
        if (t.type != prefType)
            addType(t);
    return out;
}

bool isOnPreferred(const Preferred& preferred, const Current& current)
{
    if (!preferred.isSet() || current.output != preferred.output)
        return false;
    return preferred.type.isEmpty() || current.type.isEmpty() || current.type == preferred.type;
}

bool shouldSwitchToPreferred(const QList<TypeDevices>& available, const Preferred& preferred,
                             const Current& current)
{
    if (!preferred.isSet())
        return false;
    QString type = preferred.type;
    if (type.isEmpty() || !findType(available, type))
        type = typeListingOutput(available, preferred.output);
    if (!isOutputListed(available, type, preferred.output))
        return false;
    return !(current.running && isOnPreferred(preferred, current));
}

Status makeStatus(const Preferred& preferred, const Current& current, bool suspended,
                  bool preferredAvailable, const QString& lastError)
{
    Status s;
    s.preferredName = preferred.output;
    s.suspended = suspended;
    if (suspended) {
        s.message = QStringLiteral("Audio engine is off") + dash()
                    + QStringLiteral("turn it on with the power button in the transport bar");
        return s;
    }

    if (current.running) {
        s.type = current.type;
        s.name = current.output;
        s.running = true;
        s.sampleRate = current.sampleRate;
        s.bufferSize = current.bufferSize;
        s.fallback = preferred.isSet() && !isOnPreferred(preferred, current);
        if (s.fallback) {
            s.message = QStringLiteral("Audio: %1 %2").arg(preferred.output,
                            preferredAvailable ? QStringLiteral("could not be opened")
                                               : QStringLiteral("not connected"))
                        + dash() + QStringLiteral("playing through %1").arg(current.output);
        }
        return s;
    }

    if (preferred.isSet() && !preferredAvailable)
        s.message = QStringLiteral("No audio output: %1 not connected and no other output could be opened")
                        .arg(preferred.output);
    else
        s.message = QStringLiteral("No audio output device");
    if (!lastError.isEmpty())
        s.message += QStringLiteral(" (%1)").arg(lastError.section(QLatin1Char('\n'), 0, 0).trimmed());
    s.message += dash() + QStringLiteral("open Edit > Audio Settings");
    return s;
}

QString playbackProblem(const Status& status)
{
    if (status.running)
        return {};
    return status.message.isEmpty() ? QStringLiteral("No audio output device") : status.message;
}

} // namespace OpenDaw::audiodevice
