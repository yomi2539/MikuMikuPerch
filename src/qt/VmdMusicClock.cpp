// SPDX-License-Identifier: MIT
#include "VmdMusicClock.hpp"
#include <algorithm>
#include <cmath>
namespace mmp::qtapp
{
void VmdMusicClock::reset(double musicStart, double musicOffset, bool syncToAudio)
{
    start = musicStart;
    offset = musicOffset;
    sync = syncToAudio;
    correction = 0;
}
void VmdMusicClock::observe(double wall, double position)
{
    if (!sync || !std::isfinite(wall) || !std::isfinite(position))
        return;
    const double audioWall = std::max(0., position - start) + std::max(0., offset);
    if (std::abs(audioWall - (wall + correction)) > .060)
        correction = audioWall - wall;
}
double VmdMusicClock::motionSeconds(double wall) const
{
    return std::max(0., wall - std::max(0., -offset) + correction);
}
} // namespace mmp::qtapp
