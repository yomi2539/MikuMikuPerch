// SPDX-License-Identifier: GPL-3.0-only
#include "Test.hpp"
#include <mmp/runtime3d/Math.hpp>
using namespace mmp;
RUNTIME_TEST(QuaternionSlerpUsesTheShortArcAndClampsTime)
{
    const auto end=AxisAngle({0,1,0},1.57079632679f);
    const auto halfway=SlerpRotation({},end,.5f);
    const auto point=Rotate(halfway,{1,0,0});
    NEAR(point.x,.70710678f);NEAR(point.z,-.70710678f);
    const auto opposite=SlerpRotation({}, {-end.x,-end.y,-end.z,-end.w},.5f);
    NEAR(Rotate(opposite,{1,0,0}).x,point.x);
    NEAR(SlerpRotation({},end,-1).w,1);
    NEAR(SlerpRotation({},end,2).w,end.w);
}
