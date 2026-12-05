// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Export.hpp"
#include <QObject>
#include <QImage>
#include <QJsonObject>
#include <QRegion>
#include <QSet>
#include <QHash>
#include <QUrl>
#include <array>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
namespace mmp::sdk {
class Humanoid3D;
class MotionPlayback;
struct AvatarInfo {
 QString providerId, name;
 QUrl source;
 QSet<QString> capabilities;
 QJsonObject configuration;
};
struct AvatarInput {
 bool paused=false,dozing=false,physics=true,blink=true,breath=true,look=true;
 float gazeYaw=0,gazePitch=0;bool gazeActive=false;
 std::array<float,6> mouth{};bool mouthActive=false;int expression=0;
 QString activity="idle";int direction=1;
 QPointF desktopVelocity{},desktopAcceleration{};
 int physicsFilter=3,physicsFps=60,physicsIterations=10;
};
struct RenderRequest {
 QSize logicalSize;
 qreal dpr=1;
 QPointF desktopPosition;
 bool selfShadow=true;int samples=4;bool motionBlur=false;
 int maximumTextureSize=1024;float outlineScale=1;
 float lightAzimuth=12,lightElevation=25;
 float yaw=0,height=.85f,distance=4.5f,pan=0;
 QString supportMode;
 bool fitModel=false;
 quint64 maximumPixels=4*1024*1024;
 QSize maximumPixelSize{4096,4096};
 QSize pixelSize()const{
  if(logicalSize.isEmpty()||!std::isfinite(dpr)||dpr<=0||!maximumPixels||maximumPixelSize.isEmpty())return {};
  const double w=logicalSize.width()*dpr,h=logicalSize.height()*dpr;
  const double ratio=std::min({1.,maximumPixelSize.width()/w,maximumPixelSize.height()/h,std::sqrt(double(maximumPixels)/(w*h))});
  return {std::max(1,int(w*ratio)),std::max(1,int(h*ratio))};
 }
};
struct AvatarFrame {
 QImage image;
 QRegion inputRegion;
 QHash<QString,QPointF> anchors;
 quint64 revision=0;
 QString error;
};
class MMP_SDK_API Avatar : public QObject {
 Q_OBJECT
 public:
 explicit Avatar(QObject *parent=nullptr):QObject(parent){}
 ~Avatar() override;
 virtual AvatarInfo info() const=0;
 virtual AvatarFrame render(const RenderRequest&)=0;
 virtual void advance(double,const AvatarInput&)=0;
 virtual void reset()=0;
 // Additional versioned Q_DECLARE_INTERFACE capabilities need no new base virtual slots.
 void* extension(const char*iid){return qt_metacast(iid);}
 virtual Humanoid3D* humanoid(){return nullptr;}
 virtual MotionPlayback* motion(){return nullptr;}
 virtual void Update(double seconds){advance(seconds,input_);}
 const AvatarInput& input()const{return input_;}
 void SetInput(const AvatarInput&v){input_=v;}
 std::filesystem::path IdentityPath()const{return std::filesystem::path(info().source.toLocalFile().toStdU16String());}
 QJsonObject Configuration()const{return info().configuration;}
 virtual bool CanWalk()const{return info().capabilities.contains("walk");}
 virtual bool CanSit()const{return info().capabilities.contains("sit");}
 virtual bool HasClips()const{return info().capabilities.contains("authored-animation");}
 virtual void SetPaused(bool v){input_.paused=v;}
 virtual bool Paused()const{return input_.paused;}
 virtual void SetDozing(bool v){input_.dozing=v;}
 virtual bool Dozing()const{return input_.dozing;}
 virtual void SetPhysics(bool v){input_.physics=v;}
 virtual bool PhysicsEnabled()const{return input_.physics;}
 // Desktop placement is independent of the avatar's model physics.
 virtual void SetDesktopGravity(bool enabled){desktopGravity_=enabled;}
 virtual bool DesktopGravityEnabled()const{return desktopGravity_;}
 virtual void SetPhysicsFilter(int v){input_.physicsFilter=v;}
 virtual void SetPhysicsQuality(int fps,int iterations){input_.physicsFps=fps;input_.physicsIterations=iterations;}
 virtual void ResetPhysics(){reset();}
 virtual void SetProcedural(bool blink,bool breath,bool look){input_.blink=blink;input_.breath=breath;input_.look=look;}
 virtual void SetLookTarget(float yaw,float pitch,bool active){input_.gazeYaw=yaw;input_.gazePitch=pitch;input_.gazeActive=active;}
 virtual void SetMouth(const std::array<float,6>&v,bool active){input_.mouth=v;input_.mouthActive=active;}
 virtual void SetExpression(int v){input_.expression=v;}
 Q_SIGNALS:
 void geometryChanged();
 protected:
 AvatarInput input_;
 bool desktopGravity_=true;
};
using AvatarRef=std::shared_ptr<Avatar>;
MMP_SDK_API AvatarRef adoptAvatar(Avatar*);
MMP_SDK_API QString avatarIdentity(const AvatarInfo&);
}
