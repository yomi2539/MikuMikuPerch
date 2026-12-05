// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Avatar.hpp>
#include <mmp/sdk/Humanoid3D.hpp>
#include "MmdLighting.hpp"
#include "RigBridge.hpp"
#include <mutex>
namespace mmp {
struct CharacterBounds {Vec3 lo{},hi{};};
struct OriginalModelBackend {
 virtual ~OriginalModelBackend()=default;
 RigDescription skeleton;
 virtual void evaluate(Scene&,const RigPose&,double,bool)=0;
 virtual void setGround(bool,float)=0;
 virtual void setFilter(int)=0;
 virtual void setRootMotion(Vec3,Vec3)=0;
 virtual void setPhysicsQuality(int,int)=0;
 virtual void resetPhysics()=0;
};
struct CharacterState {
 std::shared_ptr<OriginalModelBackend> original;
 Scene scene;RigBridge rig;CharacterBounds bounds;double time=0;
 CharacterState(std::shared_ptr<const Model> model,std::shared_ptr<OriginalModelBackend> backend)
  :original(std::move(backend)),scene(std::move(model)),rig(scene,nlohmann::json::object(),&original->skeleton){}
};
namespace qtapp {class QtRenderer;}
// Native PMX implementation. The desktop consumes sdk::Avatar, not this state.
class Character final : public mmp::sdk::Avatar,public mmp::sdk::Humanoid3D {
 public:
 using PoseLayer=mmp::sdk::Humanoid3D::PoseLayer;
 static std::unique_ptr<Character> FromOriginal(std::filesystem::path,Model,std::shared_ptr<OriginalModelBackend>,nlohmann::json configuration=nlohmann::json::object());
 ~Character()override;
 mmp::sdk::AvatarInfo info()const override;
 mmp::sdk::AvatarFrame render(const mmp::sdk::RenderRequest&)override;
 void advance(double,const mmp::sdk::AvatarInput&)override;
 void reset()override;
 mmp::sdk::Humanoid3D* humanoid()override{return this;}
 void Update(double,const PoseLayer&)override;
 void Update(double dt){Update(dt,{});}
 RigBridge& Rig()override{return current->rig;}
 std::shared_ptr<CharacterState> CurrentState()const{return current;}
 CharacterBounds Bounds()const{return current->bounds;}
 bool BonePosition(const std::string&,Vec3&)const override;
 bool HeadPosition(Vec3&p)const{return BonePosition("head",p);}
 bool CanWalk()const override{return current->rig.CanWalk();}
 bool CanSit()const override{return current->rig.CanSit();}
 bool HasClips()const override{return false;}
 void SetPhysics(bool)override;
 void SetPhysicsFilter(int)override;
 void SetPhysicsQuality(int,int)override;
 void ResetPhysics()override;
 void SetRootMotion(Vec3,Vec3)override;
 void SetGround(bool,float)override;
 CharacterLighting Lighting()const{return {};}
 quint64 Revision()const{return 1;}
 std::string Error()const{return {};}
 private:
 Character()=default;
 std::shared_ptr<CharacterState> current;
 mmp::sdk::AvatarInfo information;
 std::unique_ptr<qtapp::QtRenderer> renderer;
 float currentYaw=0,currentPitch=0,doze=0;
 static void Measure(CharacterState&);
};
}
