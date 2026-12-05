// SPDX-License-Identifier: GPL-3.0-only
#include "pmx/OriginalModel.hpp"
#include "VmdMotion.hpp"
#include "PetMotion.hpp"
#include "QtTestSupport.hpp"
#include <QDataStream>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
using namespace mmp;
using namespace mmp::qtapp;
using namespace mmptest;
namespace {
enum class Style { Baked, Moving, Fixed, Switching, LateSwitch, LateOff, NoSwitches, ParentMoving };
void writeClip(const QString &path, Style style=Style::Baked) {
    const bool movingTarget=style==Style::Moving||style==Style::NoSwitches, switching=style==Style::Switching,
               offsetTarget=style==Style::Fixed, lateSwitch=style==Style::LateSwitch, lateOff=style==Style::LateOff;
    QFile file(path);require(file.open(QIODevice::WriteOnly),"cannot write VMD foot fixture");
    QDataStream out(&file);out.setByteOrder(QDataStream::LittleEndian);out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    auto header=QByteArray("Vocaloid Motion Data 0002").leftJustified(50,0);out.writeRawData(header.constData(),50);
    struct Track {const char *name;float angle;};
    const Track tracks[]={{"8db691ab",.6f},{"8db682d082b4",-1.2f},{"8db691ab8ef1",.2f},
                          {"894591ab",.6f},{"894582d082b4",-1.2f},{"894591ab8ef1",.2f}};
    out<<quint32(18+(movingTarget?6:2)+(style==Style::ParentMoving?3:0));
    auto key=[&](const char *name,int frame,Vec3 p,float angle) {
        const auto bytes=QByteArray::fromHex(name).leftJustified(15,0);out.writeRawData(bytes.constData(),15);
        out<<quint32(frame)<<p.x<<p.y<<p.z<<std::sin(angle/2)<<0.f<<0.f<<std::cos(angle/2);
        const QByteArray curve(64,20);out.writeRawData(curve.constData(),64);
    };
    for(auto track:tracks)for(int frame:{0,30,90})key(track.name,frame,{},frame?track.angle:0);
    for(const char *name:{"8db691ab8268826a","894591ab8268826a"}) {
        key(name,0,offsetTarget?Vec3{0,4,-4}:Vec3{},0);
        if(movingTarget){key(name,30,{0,4,-4},0);key(name,90,{0,4,-4},0);}
    }
    if(style==Style::ParentMoving)
        for(int frame:{0,30,90})key("8db691ab494b9065",frame,frame?Vec3{0,4,-4}:Vec3{},0);
    out<<quint32(0); // morphs; older VMDs can end here
    if(style==Style::NoSwitches)return;
    out<<quint32(0)<<quint32(0)<<quint32(0); // camera, light, shadow
    const std::vector<int> frames=lateOff?std::vector<int>{20}:lateSwitch?std::vector<int>{20,30}:
        switching?std::vector<int>{0,15,30}:std::vector<int>{0};
    out<<quint32(frames.size());
    for(int frame:frames) {
        out<<quint32(frame)<<quint8(1)<<quint32(2);
        for(const char *name:{"8db691ab8268826a","894591ab8268826a"}) {
            const auto bytes=QByteArray::fromHex(name).leftJustified(20,0);out.writeRawData(bytes.constData(),20);
            out<<quint8(lateOff?false:lateSwitch?frame==30:!switching||frame==15);
        }
    }
}
Vec3 foot(Character &actor,int side=0){const auto state=actor.CurrentState();return TransformPoint(state->scene.WorldMatrices().at(size_t(state->rig.Bone(side?"rightFoot":"leftFoot"))),{});}
void sample(Character &actor,const VmdMotion &clip,double frame){const auto binding=clip.bind(actor.CurrentState()->rig.Description());actor.Update(0,[&](RigBridge&,RigPose &pose,double){clip.sample(binding,frame,1,pose);});}
std::unique_ptr<Character> open(const char *file){auto actor=openOriginalModel(std::filesystem::path(file));actor->SetPhysics(false);actor->SetProcedural(false,false,false);return actor;}
Model skeleton(){Model m;auto node=[&](const char *name,int parent,Vec3 p){Node n;n.name=name;n.parent=parent;n.position=p;m.nodes.push_back(n);};
    node("Root",-1,{});node("Hip",0,{0,.9f,0});node("Spine",1,{0,.14f,0});node("Neck",2,{0,.25f,0});node("Head",3,{0,.11f,0});
    node("L_Thigh",1,{.1f,0,0});node("L_Calf",5,{0,-.44f,-.015f});node("L_Foot",6,{0,-.44f,.015f});
    node("R_Thigh",1,{-.1f,0,0});node("R_Calf",8,{0,-.44f,-.015f});node("R_Foot",9,{0,-.44f,.015f});return m;}
}
int main(int argc,char **argv){QApplication app(argc,argv);ApplicationPaths paths(app,"MmpVmdFootTest");try {
    require(argc==4,"IK_MODEL FK_MODEL IDLE required");QTemporaryDir temp;const auto baked=temp.filePath("baked.vmd");writeClip(baked);VmdMotion clip(baked);
    auto actor=open(argv[1]),reference=open(argv[2]);sample(*actor,clip,30);sample(*reference,clip,30);
    require(Length(foot(*actor)-foot(*reference))<.01f,"static zero-frame foot IK overrode baked VMD leg animation in PMX");
    Scene scene{skeleton()};RigBridge rig(scene);auto pose=rig.ReadPose();clip.sample(clip.bind(rig.Description()),30,1,pose);rig.ApplyPose(pose);
    require(TransformPoint(scene.WorldMatrices().at(7),{}).y>.12f,"shared humanoid foot solver pinned a baked VMD leg to its rest target");
    {
        const auto path=temp.filePath("moving-parent.vmd");writeClip(path,Style::ParentMoving);VmdMotion parentClip(path);
        Scene nativeScene{skeleton()};RigBridge nativeRig(nativeScene,{{"humanoidMotion",true}});auto nativePose=nativeRig.ReadPose();
        parentClip.sample(parentClip.bind(nativeRig.Description()),30,1,nativePose);
        const auto& aliases=nativeRig.Description().boneAliases;
        require(nativePose.boneKeys[size_t(aliases.at(L"左足ＩＫ"))].ikEnabled,"moving IK parent was incorrectly classified as baked FK");
        require(!nativePose.boneKeys[size_t(aliases.at(L"右足ＩＫ"))].ikEnabled,"a moving left parent disabled baked-FK detection for the right leg");
        nativeRig.ApplyPose(nativePose);const auto p=TransformPoint(nativeScene.WorldMatrices()[size_t(nativeRig.Bone("leftFoot"))],{});
        require(Length(p-Vec3{.1f,.34f,-.32f})<.001f,"neutral child target ignored authored parent movement");
    }
    const auto moving=temp.filePath("moving.vmd");writeClip(moving,Style::Moving);VmdMotion movingClip(moving);sample(*actor,movingClip,30);
    require(Length(foot(*actor)-Vec3{-.08f,.32f,.32f})<.015f,"animated VMD foot IK target was disabled or missed");
    const auto fixed=temp.filePath("fixed.vmd");writeClip(fixed,Style::Fixed);VmdMotion fixedClip(fixed);sample(*actor,fixedClip,30);
    require(Length(foot(*actor)-Vec3{-.08f,.32f,.32f})<.015f,"intentional nonzero planted foot IK was disabled");
    const auto switching=temp.filePath("switch.vmd");writeClip(switching,Style::Switching);VmdMotion switchClip(switching);
    sample(*actor,switchClip,10);sample(*reference,switchClip,10);require(Length(foot(*actor)-foot(*reference))<.01f,"VMD IK-off key was ignored");
    sample(*actor,switchClip,20);require(Length(foot(*actor)-Vec3{-.08f,0,0})<.015f,"VMD IK-on key did not plant the foot");
    sample(*actor,switchClip,30);sample(*reference,switchClip,30);require(Length(foot(*actor)-foot(*reference))<.01f,"VMD IK switch did not release the foot again");
    const auto noSwitches=temp.filePath("no-switches.vmd");writeClip(noSwitches,Style::NoSwitches);VmdMotion noSwitchClip(noSwitches);
    const auto bakedBinding=clip.bind(actor->CurrentState()->rig.Description()), incoming=noSwitchClip.bind(actor->CurrentState()->rig.Description());
    actor->Update(0,[&](RigBridge&,RigPose &pose,double){clip.sample(bakedBinding,30,1,pose);noSwitchClip.sample(incoming,30,1,pose);});
    require(Length(foot(*actor)-Vec3{-.08f,.32f,.32f})<.015f,"incoming IK motion without metadata inherited disabled IK from baked idle");
    const auto lateOff=temp.filePath("late-off.vmd");writeClip(lateOff,Style::LateOff);VmdMotion lateOffClip(lateOff);
    sample(*actor,lateOffClip,10);require(Length(foot(*actor)-Vec3{-.08f,0,0})<.015f,"single late IK-off key disabled the foot before its frame");
    const auto late=temp.filePath("late.vmd");writeClip(late,Style::LateSwitch);VmdMotion lateClip(late);
    sample(*actor,lateClip,10);require(Length(foot(*actor)-Vec3{-.08f,0,0})<.015f,"VMD disabled IK before its first switch key");
    sample(*actor,lateClip,25);sample(*reference,lateClip,25);require(Length(foot(*actor)-foot(*reference))<.01f,"late VMD IK-off switch was ignored");
    actor=open(argv[1]);PetMotion motion(argv[3]);actor->Update(0,[&](RigBridge &r,RigPose &p,double dt){motion.apply(r,p,dt);});
    motion.setAutomatic(false);QString error;require(motion.playVmd(baked,error),"cannot start local baked VMD");
    for(int i=0;i<60;++i)actor->Update(1./30,[&](RigBridge &r,RigPose &p,double dt){motion.apply(r,p,dt);});
    require(foot(*actor).y>.07f,"local VMD playback pinned the foot after fading in");
    for(int i=0;i<120;++i)actor->Update(1./30,[&](RigBridge &r,RigPose &p,double dt){motion.apply(r,p,dt);});
    require(!motion.playing()&&std::abs(foot(*actor).y)<.025f,"VMD completion left foot IK disabled or a stale leg pose");
    std::puts("baked FK legs, moving/planted IK, authored switches and local playback reset passed");
}catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
