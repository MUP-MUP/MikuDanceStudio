#pragma once

#include <algorithm>
#include <cstddef>

namespace mikudancestudio {

inline constexpr int kTimelineHitGridStride = 200;
inline constexpr int kTimelineFrameColumnWidth = 13;
inline constexpr int kTimelineTrackRowHeight = 14;
inline constexpr int kTimelineFirstFrameX = 100;

// Timeline sits below the viewport: all timeline Y coordinates are offset
// by this origin (0 in separate-window mode). Set on window resize.
inline int& TimelineOriginY() {
    static int origin = 0;
    return origin;
}
// Fraction of client height given to the timeline; adjusted by dragging
// the splitter bar between viewport and timeline.
inline float& TimelineHeightRatio() {
    static float ratio = 0.38f;
    return ratio;
}
inline bool OnTimelineSplitter(int y) {
    const int origin = TimelineOriginY();
    return origin > 0 && y >= origin - 4 && y <= origin + 4;
}
inline int TimelineFirstTrackY() { return 160 + TimelineOriginY(); }
inline constexpr int kTimelineFixedTracks = 4;
inline int TimelineFirstAccessoryY() {
    return TimelineFirstTrackY() + kTimelineFixedTracks * kTimelineTrackRowHeight;
}
inline constexpr int kTimelinePanelLeft = 6;
inline int TimelinePanelTop() { return 145 + TimelineOriginY(); }

// Zero means an empty model cell. The first key and collapsed groups have
// distinct hit values because no individual key index identifies a group.
inline constexpr int kTimelineTrackBottomInset = 248;
inline constexpr int kTimelineTrackNameRight = 95;
inline constexpr int kTimelineRightInset = 18;
inline constexpr int kTimelineBoxRightInset = 22;

// The first hit area extends left of the ruler. Integer division maps x=96..99 to column 0.
inline constexpr int TimelineColumnAt(int x) {
    return (x - kTimelineFirstFrameX) / kTimelineFrameColumnWidth;
}

inline int TimelineRowAt(int y) {
    return (y - TimelineFirstTrackY()) / kTimelineTrackRowHeight;
}

inline constexpr int TimelineColumnCount(int sidebar) {
    return (sidebar - 84) / kTimelineFrameColumnWidth;
}

inline bool OnTimelineRuler(int x, int y, int sidebar) {
    return x > kTimelineFirstFrameX && x < sidebar - kTimelineRightInset &&
           y >= TimelinePanelTop() && y < TimelineFirstTrackY();
}

// The sidebar grip is gone in the stacked layout.
inline constexpr bool OnSidebarGrip(int, int, int, int) { return false; }

inline constexpr int kTimelineRootHit = -10;
inline constexpr int kTimelineSelectedGroup = -1;
inline constexpr int kTimelineUnselectedGroup = -2;

inline constexpr std::size_t TimelineCell(int column, int track) {
    return static_cast<std::size_t>(column) * kTimelineHitGridStride + track;
}

// The hit maps are column-major. A captured mouse can leave the panel in any direction.
template <class Visit>
void VisitTimelineSelectionCells(int firstColumn, int lastColumn, int firstTrack, int lastTrack,
                                 Visit&& visit) {
    lastColumn = std::min(lastColumn, kTimelineHitGridStride);
    lastTrack = std::min(lastTrack, kTimelineHitGridStride);
    for (int column = std::max(0, firstColumn); column < lastColumn; ++column)
        for (int track = std::max(0, firstTrack); track < lastTrack; ++track)
            visit(TimelineCell(column, track), track);
}

} // namespace mikudancestudio
