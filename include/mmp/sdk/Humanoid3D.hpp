// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/runtime3d/RigBridge.hpp>
#include <functional>
namespace mmp::sdk {
class Humanoid3D {
 public:
 using PoseLayer=std::function<void(::mmp::RigBridge&,::mmp::RigPose&,double)>;
 virtual ~Humanoid3D()=default;
 virtual void Update(double,const PoseLayer&)=0;
 virtual ::mmp::RigBridge& Rig()=0;
 virtual bool BonePosition(const std::string&,::mmp::Vec3&)const=0;
 virtual void SetRootMotion(::mmp::Vec3,::mmp::Vec3)=0;
 virtual void SetGround(bool,float)=0;
};
}
