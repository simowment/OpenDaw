#pragma once

// What the playlist (TimelineView) shows of the pattern workflow, without any
// widget, so it can be tested headless.
//
// FL Studio's model: the playlist has its own tracks ("Playlist 1", ...);
// a pattern placement is ONE block on ONE of them, and the channels never
// appear in the playlist. In OpenDaw a placement is one MIDI clip per used
// channel on that channel's track (needed for audio and mixer routing), so
// the playlist
//  - draws every placement as one block on its lane (PatternManager's
//    OpenDaw_playlistLane), and
//  - hides a channel track when everything on it is pattern clips (an empty
//    channel included): those clips are already shown by the blocks. Tracks
//    with other clips, audio tracks, buses and folders stay. "Show channel
//    tracks" (QSettings playlist/showChannelTracks) shows them all again.
//
// Message thread only.

#include "engine/EditManager.h"
#include "engine/PatternManager.h"
#include <QColor>
#include <QString>
#include <QVector>

namespace OpenDaw::playlist {

inline constexpr const char* kShowChannelTracksKey = "playlist/showChannelTracks";

// True when the track is a pattern channel (a MIDI, non-bus track) and every
// clip on it is a placement clip of an existing pattern. Such tracks are
// hidden from the playlist unless "Show channel tracks" is on.
bool isPatternOnlyChannel(EditManager& em, const PatternManager& pm, te::AudioTrack* track);

// `items` (EditManager::getDisplayItems()) without the tracks the playlist
// hides. Folders are kept. With no pattern manager, or with
// showChannelTracks, it is `items` unchanged.
QVector<EditManager::DisplayItem> shownDisplayItems(EditManager& em, const PatternManager* pm,
                                                    bool showChannelTracks,
                                                    const QVector<EditManager::DisplayItem>& items);

// One placement as the playlist draws it: one block on one lane.
struct PatternBlock {
    int placementId = 0;
    int patternId = 0;
    int lane = 0;
    double startBeat = 0.0;
    double lengthBeats = 0.0;
    QString name;
    QColor colour;
    bool muted = false;   // its lane is muted (or another lane is soloed): drawn dimmed
};

// Every placement of every pattern, one block each (sorted by start).
QVector<PatternBlock> patternBlocks(const PatternManager& pm);

// Lanes the playlist shows: one past the last used lane plus one empty lane
// to drop into (at least 1). `usedLanes` (PatternManager::
// usedPlaylistLaneCount: lanes holding blocks or settings) widens it, so a
// renamed or muted empty lane stays shown.
int laneCount(const QVector<PatternBlock>& blocks, int usedLanes = 0);

// The colour a lane is drawn with: its own, else `fallback` (the theme's).
QColor laneColour(const PlaylistLaneInfo& lane, const QColor& fallback);

// A key that changes whenever what the lane headers show changes.
QString laneStateKey(const QVector<PlaylistLaneInfo>& lanes);

// A key that changes whenever what a pattern's block preview shows changes
// (length, notes of any channel, colour).
QString patternPreviewKey(const Pattern& p);

} // namespace OpenDaw::playlist
