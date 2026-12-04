#pragma once

#include <QtGlobal>

namespace OpenDaw {

// True when `pid` is a running process started from an executable with the
// same file name as this one (another OpenDaw window). Used so a second
// instance never offers, or deletes, the autosaves of a live session.
// Kept out of EditManager.cpp so <windows.h> stays away from JUCE headers.
bool isOtherLiveInstance(qint64 pid);

} // namespace OpenDaw
