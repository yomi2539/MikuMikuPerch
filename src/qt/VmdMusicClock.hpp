// SPDX-License-Identifier: MIT
#pragma once
namespace mmp::qtapp
{
// Input times are seconds. Only observe fresh audio positions; interpolate between them.
class VmdMusicClock
{
  public:
    void reset(double musicStart, double offset, bool sync);
    void observe(double wall, double position);
    double motionSeconds(double wall) const;

  private:
    double start = 0, offset = 0, correction = 0;
    bool sync = true;
};
} // namespace mmp::qtapp
