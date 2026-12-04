#include "PlaylistLanes.h"

#include <algorithm>
#include <unordered_map>

namespace OpenDaw::playlist {

bool isPatternOnlyChannel(EditManager& em, const PatternManager& pm, te::AudioTrack* track)
{
    if (!track || !em.isMidiTrack(track) || em.isBusTrack(track)) return false;
    for (auto* clip : track->getClips())
        if (!clip || pm.patternOfClip(clip) == 0) return false;
    return true;
}

QVector<EditManager::DisplayItem> shownDisplayItems(EditManager& em, const PatternManager* pm,
                                                    bool showChannelTracks,
                                                    const QVector<EditManager::DisplayItem>& items)
{
    if (!pm || showChannelTracks) return items;
    QVector<EditManager::DisplayItem> out;
    out.reserve(items.size());
    for (const auto& item : items) {
        if (item.type == EditManager::DisplayItem::Track && isPatternOnlyChannel(em, *pm, item.track))
            continue;
        out.push_back(item);
    }
    return out;
}

QVector<PatternBlock> patternBlocks(const PatternManager& pm)
{
    QVector<PatternBlock> out;
    const auto placements = pm.placements(0);
    if (placements.isEmpty()) return out;
    std::unordered_map<int, Pattern> byId;
    for (auto& p : pm.patterns()) byId.emplace(p.id, p);
    out.reserve(placements.size());
    std::unordered_map<int, bool> laneMuted;
    for (const auto& pl : placements) {
        auto it = byId.find(pl.patternId);
        if (it == byId.end()) continue;
        PatternBlock b;
        b.placementId = pl.placementId;
        b.patternId = pl.patternId;
        b.lane = std::max(0, pl.lane);
        b.startBeat = pl.startBeat;
        b.lengthBeats = it->second.lengthBeats();
        b.name = it->second.name;
        b.colour = it->second.colour;
        auto m = laneMuted.find(b.lane);
        if (m == laneMuted.end()) m = laneMuted.emplace(b.lane, pm.playlistLane(b.lane).effectivelyMuted).first;
        b.muted = m->second;
        out.push_back(b);
    }
    return out;
}

int laneCount(const QVector<PatternBlock>& blocks, int usedLanes)
{
    int maxLane = usedLanes - 1;
    for (const auto& b : blocks) maxLane = std::max(maxLane, b.lane);
    return std::clamp(maxLane + 2, 1, PatternManager::kMaxPlaylistLane + 1);
}

QColor laneColour(const PlaylistLaneInfo& lane, const QColor& fallback)
{
    return lane.colour.isValid() ? lane.colour : fallback;
}

QString laneStateKey(const QVector<PlaylistLaneInfo>& lanes)
{
    QString key;
    for (const auto& l : lanes) {
        if (!l.customName && !l.colour.isValid() && !l.muted && !l.solo && !l.effectivelyMuted) continue;
        key += QString::number(l.lane) + QLatin1Char('"') + l.name + QLatin1Char('"')
             + (l.colour.isValid() ? l.colour.name() : QString()) + (l.muted ? QLatin1Char('M') : QLatin1Char('-'))
             + (l.solo ? QLatin1Char('S') : QLatin1Char('-')) + (l.effectivelyMuted ? QLatin1Char('m') : QLatin1Char('-'))
             + QLatin1Char(';');
    }
    return key;
}

QString patternPreviewKey(const Pattern& p)
{
    QString key;
    key.reserve(64 + 24 * p.channels.size());
    key += QString::number(p.lengthSteps) + QLatin1Char('/') + QString::number(p.stepsPerBeat)
         + QLatin1Char('/') + QString::number(p.colour.rgba(), 16);
    for (const auto& ch : p.channels) {
        key += QLatin1Char('|') + QString::number(qulonglong(ch.trackId.getRawID())) + QLatin1Char(':');
        for (const auto& n : ch.notes)
            key += QString::number(n.startStep, 'g', 6) + QLatin1Char('+')
                 + QString::number(n.lengthSteps, 'g', 6) + QLatin1Char('n') + QString::number(n.note)
                 + QLatin1Char(',');
    }
    return key;
}

} // namespace OpenDaw::playlist
