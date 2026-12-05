// SPDX-License-Identifier: GPL-3.0-only
#include "VmdMotion.hpp"
#include <QApplication>
#include <QDataStream>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
using namespace mmp;
namespace {
void Require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
Model Skeleton()
{
    Model model;
    auto add=[&](const char* name,int parent,Vec3 p){Node n;n.name=n.path=name;n.parent=parent;n.position=p;model.nodes.push_back(n);};
    add("Root",-1,{});add("Hip",0,{0,1.1f,0});add("Spine",1,{0,.2f,0});
    add("L_Thigh",1,{.1f,0,0});add("L_Calf",3,{0,-.5f,0});add("L_Foot",4,{0,-.5f,0});
    add("L_Toe",5,{0,-.1f,-.2f});return model;
}
void WriteVmd(const QString& path)
{
    QFile file(path);Require(file.open(QIODevice::WriteOnly),"cannot create toe VMD fixture");
    QDataStream out(&file);out.setByteOrder(QDataStream::LittleEndian);out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    const auto header=QByteArray("Vocaloid Motion Data 0002").leftJustified(50,0);out.writeRawData(header.constData(),50);out<<quint32(5);
    auto key=[&](const char* name,int frame,Vec3 p,Quat q){
        const auto bytes=QByteArray::fromHex(name).leftJustified(15,0);out.writeRawData(bytes.constData(),15);
        out<<quint32(frame)<<p.x<<p.y<<p.z<<q.x<<q.y<<q.z<<q.w;
        const QByteArray curve(64,20);out.writeRawData(curve.constData(),64);
    };
    key("8db691ab494b9065",0,{1,.5f,0},AxisAngle({0,0,1},.2f)); // foot IK parent
    key("8db691ab8268826a",0,{0,.2f,0},AxisAngle({0,1,0},.6f)); // foot IK
    key("8db691ab8ef1",0,{},AxisAngle({0,0,1},.3f)); // ankle FK
    for(int frame:{0,30})key("8db682c282dc90e68268826a",frame,{1,.4f,0},{}); // toe IK
    out<<quint32(0)<<quint32(0)<<quint32(0)<<quint32(0)<<quint32(3);
    for(int frame:{0,10,20})
    {
        out<<quint32(frame)<<quint8(1)<<quint32(2);
        for(const char* name:{"8db691ab8268826a","8db682c282dc90e68268826a"})
        {
            const auto bytes=QByteArray::fromHex(name).leftJustified(20,0);out.writeRawData(bytes.constData(),20);
            out<<quint8(QByteArray(name)=="8db691ab8268826a"||frame!=10);
        }
    }
}
}
int main(int argc,char** argv)
{
    QApplication app(argc,argv);
    try
    {
        QTemporaryDir temporary;const auto path=temporary.filePath("toe.vmd");WriteVmd(path);
        qtapp::VmdMotion clip(path);Scene scene(Skeleton());RigBridge rig(scene,{{"humanoidMotion",true}});
        const auto binding=clip.bind(rig.Description());const auto& aliases=rig.Description().boneAliases;
        const int target=aliases.at(L"左つま先ＩＫ"),ankle=rig.Bone("leftFoot"),toe=rig.Bone("leftToe");
        auto sample=[&](int frame){scene.Restore();auto pose=rig.ReadPose();clip.sample(binding,frame,1,pose);rig.ApplyPose(pose);return pose;};
        auto assertTarget=[&]{
            const auto world=scene.WorldMatrices();const auto foot=rig.NativeToHost(TransformPoint(world[size_t(ankle)],{}));
            const Vec3 position{2.25f-1.35f*std::sin(.2f),.6f+1.35f*std::cos(.2f),0};
            Require(Length(foot-position)<.0125f,"VMD foot IK parent did not move the ankle target");
            const auto actual=Normalize(rig.NativeToHost(TransformPoint(world[size_t(toe)],{})-TransformPoint(world[size_t(ankle)],{})));
            const auto direction=Vec3{std::cos(.6f)-2.5f*std::sin(.6f),-.85f,-std::sin(.6f)-2.5f*std::cos(.6f)};
            const auto expected=Normalize(Rotate(AxisAngle({0,0,1},.2f),direction));
            Require(Dot(actual,expected)>.9999f,"VMD toe IK target did not orient the ankle");
        };
        const auto initial=sample(0);Require(initial.boneKeys[size_t(target)].ikEnabled,"toe IK initial state lost");assertTarget();
        const auto enabledRotation=RotationOf(scene.WorldMatrices()[size_t(ankle)]);
        const auto disabled=sample(15);Require(!disabled.boneKeys[size_t(target)].ikEnabled,"toe IK off switch ignored");
        const auto disabledRotation=RotationOf(scene.WorldMatrices()[size_t(ankle)]);
        const float dot=enabledRotation.x*disabledRotation.x+enabledRotation.y*disabledRotation.y+
                        enabledRotation.z*disabledRotation.z+enabledRotation.w*disabledRotation.w;
        Require(std::abs(dot)<.999f,"toe IK disabled still forced the ankle orientation");
        const auto restored=sample(25);Require(restored.boneKeys[size_t(target)].ikEnabled,"toe IK on switch ignored");assertTarget();
        std::cout<<"VMD foot-parent transforms, toe target orientation and authored IK switches passed\n";
    }
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
