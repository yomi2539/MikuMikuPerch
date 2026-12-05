// SPDX-License-Identifier: GPL-3.0-only
#include "pmx/OriginalModel.hpp"
#include "../GeneratedMotion.hpp"
#include <QApplication>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace mmp;
namespace {
void Require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
Model Skeleton(int reversedAxes)
{
    Model model;
    auto add=[&](const std::string& name,int parent,Vec3 position){
        Node n;n.name=n.path=name;n.parent=parent;n.position=position;model.nodes.push_back(n);
    };
    add("Root",-1,{});add("Hip",0,{0,.8f,0});add("Spine",1,{0,.2f,0});
    add("Neck",2,{0,.4f,0});add("Head",3,{0,.1f,0});
    for(int side=0;side<2;++side)
    {
        const std::string prefix=side==0?"L_":"R_";const float sign=side==0?1.f:-1.f;
        const int arm=int(model.nodes.size());
        add(prefix+"UpperArm",2,{sign*.2f,.3f,0});
        add(prefix+"ForeArm",arm,{sign*.2f,0,0});add(prefix+"Hand",arm+1,{sign*.2f,0,0});
        if(reversedAxes&(1<<side))
        {
            // Reverse the authored local X without changing the rest geometry.
            const auto turn=AxisAngle({0,1,0},3.14159265359f);
            model.nodes[size_t(arm)].rotation=turn;
            auto& child=model.nodes[size_t(arm+1)];
            child.position=Rotate(Conjugate(turn),child.position);child.rotation=Conjugate(turn);
        }
        const int thigh=int(model.nodes.size());
        add(prefix+"Thigh",1,{sign*.1f,0,0});add(prefix+"Calf",thigh,{0,-.4f,-.01f});
        add(prefix+"Foot",thigh+1,{0,-.4f,.01f});
    }
    return model;
}
struct NativeActor
{
    Scene scene;RigBridge rig;
    explicit NativeActor(int axes):scene(Skeleton(axes)),rig(scene,{{"humanoidMotion",true}}){}
    void Update(double dt,const sdk::Humanoid3D::PoseLayer& layer)
    {
        scene.Restore();auto pose=rig.ReadPose();layer(rig,pose,dt);rig.ApplyPose(pose);
    }
    bool BonePosition(const std::string& semantic,Vec3& point) const
    {
        const int node=rig.Bone(semantic);if(node<0)return false;
        point=rig.NativeToHost(TransformPoint(scene.WorldMatrices()[size_t(node)],{}));return true;
    }
};
double Correlation(const std::vector<float>& a,const std::vector<float>& b)
{
    double ma=0,mb=0;for(size_t i=0;i<a.size();++i){ma+=a[i];mb+=b[i];}
    ma/=a.size();mb/=a.size();double xy=0,xx=0,yy=0;
    for(size_t i=0;i<a.size();++i){const double x=a[i]-ma,y=b[i]-mb;xy+=x*y;xx+=x*x;yy+=y*y;}
    return xy/std::sqrt(xx*yy);
}
template<class Actor> std::array<double,4> PhaseCorrelation(Actor& actor,RigBridge& rig,int direction)
{
    MikuMikuPerch::GeneratedMotion motion;motion.Setup(rig.Description(),{});
    motion.SetAutoGestures(false);motion.SetActivity(MikuMikuPerch::Activity::Walk,direction);
    std::array<std::vector<float>,2> feet,arms,hands;
    Vec3 forward;
    for(int frame=0;frame<240;++frame)
    {
        actor.Update(1./60,[&](RigBridge&,RigPose& pose,double dt){
            motion.Apply(pose,dt,true);forward=Rotate(pose.boneKeys[size_t(rig.Bone("hip"))].rotation,{0,0,-1});
        });
        if(frame<60)continue;
        for(int side=0;side<2;++side)
        {
            const std::string prefix=side==0?"left":"right";Vec3 hip,foot,arm,elbow,hand;
            Require(actor.BonePosition("hip",hip)&&actor.BonePosition(prefix+"Foot",foot)&&
                    actor.BonePosition(prefix+"UpperArm",arm)&&actor.BonePosition(prefix+"ForeArm",elbow)&&
                    actor.BonePosition(prefix+"Hand",hand),"gait skeleton is incomplete");
            feet[size_t(side)].push_back(Dot(foot-hip,forward));
            arms[size_t(side)].push_back(Dot(elbow-arm,forward));
            hands[size_t(side)].push_back(Dot(hand-arm,forward));
        }
    }
    return {Correlation(feet[0],arms[0]),Correlation(feet[1],arms[1]),Correlation(feet[0],hands[0]),Correlation(feet[1],hands[1])};
}
}
int main(int argc,char** argv)
{
    qputenv("MIKUMIKUPERCH_SEED","101");QApplication app(argc,argv);
    try
    {
        Require(argc==2,"pass the native PMX IK fixture");bool correct=true;
        for(int direction:{1,-1})
        {
            auto pmx=qtapp::openOriginalModel(argv[1]);pmx->SetProcedural(false,false,false);pmx->SetPhysics(false);
            const auto reference=PhaseCorrelation(*pmx,pmx->Rig(),direction);
            for(double phase:reference)Require(phase<-.75,"PMX reference does not have opposite arm/leg phases");
            for(int axes:{3,0,1,2})
            {
                NativeActor native(axes);const auto measured=PhaseCorrelation(native,native.rig,direction);
                for(int joint=0;joint<4;++joint)
                {
                    std::cout<<"direction="<<direction<<" axes="<<axes<<" side="<<joint%2
                             <<" joint="<<(joint<2?"arm":"hand")<<" PMX="<<reference[size_t(joint)]<<" native="<<measured[size_t(joint)]<<'\n';
                    correct=correct&&measured[size_t(joint)]<-.75&&std::abs(measured[size_t(joint)]-reference[size_t(joint)])<.15;
                }
            }
        }
        Require(correct,"native humanoid arm/leg phase differs from the PMX reference");
        {
            NativeActor native(0);MikuMikuPerch::GeneratedMotion motion;motion.Setup(native.rig.Description(),{});
            motion.SetAutoGestures(false);motion.SetClipSpeed(0,1);motion.SetActivity(MikuMikuPerch::Activity::Walk,-1);
            const auto& aliases=native.rig.Description().boneAliases;
            for(int frame=0;frame<240;++frame)
                native.Update(1./60,[&](RigBridge&,RigPose& pose,double dt){
                    auto& parent=pose.boneKeys[size_t(aliases.at(L"左足IK親"))];parent.position={1,.5f,0};parent.rotation=AxisAngle({0,0,1},.2f);
                    auto& foot=pose.boneKeys[size_t(aliases.at(L"左足ＩＫ"))];foot.position={.25f,0,-.3f};foot.rotation=AxisAngle({1,0,0},.1f);
                    motion.Apply(pose,dt,true);
                });
            Vec3 point;Require(native.BonePosition("leftFoot",point),"missing custom-gait foot");
            const Vec3 expected{-.3f,.6f+.25f*std::sin(.2f)-.1f*std::cos(.2f),-(2.25f+.25f*std::cos(.2f)+.1f*std::sin(.2f))};
            std::cout<<"custom-gait ankle residual in rig units="<<Length(point-expected)<<'\n';
            // Preserve the authored world-space target within the native MMD
            // solver's millimetre convergence precision, including bent rest legs.
            Require(Length(point-expected)<.025f,"custom gait turned a parent-local foot offset as a world-space target");
            const auto world=native.scene.WorldMatrices();
            const auto forward=Normalize(TransformVector(world[size_t(native.rig.Bone("leftFoot"))],{0,0,-1}));
            const Vec3 expectedForward{-std::cos(.1f),std::cos(.2f)*std::sin(.1f),std::sin(.2f)*std::sin(.1f)};
            Require(Dot(forward,expectedForward)>.9999f,"custom gait composed foot-parent rotation in the wrong order");
        }
        std::cout<<"PMX and native humanoids keep opposite arm/leg phases for both directions and all local X signs\n";
    }
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
