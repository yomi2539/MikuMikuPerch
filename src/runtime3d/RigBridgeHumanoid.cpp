// SPDX-License-Identifier: MIT
// Copyright (c) 2024 noname
// Adapted from babylon-mmd, src/Runtime/Util/humanoidMmd.ts:
// LinkedBoneProxy.computeBoneFinalMatrix/apply and its virtual MMD skeleton.
// https://github.com/noname0310/babylon-mmd
// See licenses/babylon-mmd-MIT.txt for the retained upstream license.
#include <mmp/runtime3d/RigBridge.hpp>
#include <algorithm>
#include <functional>

namespace mmp {
void RigBridge::InitializeHumanoidMotion(const nlohmann::json& profile)
{
    if(root<0||center<0||groove<0)throw AssetError("humanoid motion requires a root");
    const auto footReference=profile.value("mmdFootReference",nlohmann::json::object());
    if(!footReference.is_object())throw AssetError("MMD foot reference must be an object");
    auto referenceOffset=[](const nlohmann::json& reference,const char* key,bool allowZero=false) {
        if(!reference.is_object()||!reference.contains(key))throw AssetError("MMD foot reference is missing its toe offset");
        const auto& value=reference.at(key);
        if(!value.is_array()||value.size()!=3||!std::all_of(value.begin(),value.end(),[](const auto& v){return v.is_number();}))
            throw AssetError("MMD foot reference offsets must have three coordinates");
        const Vec3 offset{value[0].template get<float>(),value[1].template get<float>(),value[2].template get<float>()};
        if(!Finite(offset)||(!allowZero&&Length(offset)<1e-5f))throw AssetError("MMD foot reference coordinates are invalid");
        return offset;
    };
    // MMD control bones remain present even when the native skin has no such
    // joint. Their accumulated rotation is projected onto the next mapped bone.
    auto control=[&](const std::string& semantic,const std::wstring& alias,int from,int to) {
        if(from<0||to<0)return;
        int node=Bone(semantic);
        if(node<0)
        {
            RigBone bone;bone.position=(description.bones[size_t(from)].position+description.bones[size_t(to)].position)*.5f;
            bone.fixedAxis=true;bone.fixAxis=Normalize(description.bones[size_t(to)].position-description.bones[size_t(from)].position,{1,0,0});
            node=int(description.bones.size());description.bones.push_back(bone);description.semanticBones[semantic]=node;
        }
        description.boneAliases[alias]=node;
    };
    for(const char* side:{"left","right"})
    {
        const std::string s=side;const std::wstring j=s=="left"?L"左":L"右";
        control(s+"ArmTwist",j+L"腕捩",Bone(s+"UpperArm"),Bone(s+"ForeArm"));
        control(s+"HandTwist",j+L"手捩",Bone(s+"ForeArm"),Bone(s+"Hand"));
        control(s+"Thumb0",j+L"親指０",Bone(s+"Thumb1"),Bone(s+"Thumb1"));
    }
    std::array<int,2> footParents{-1,-1},toeTargets{-1,-1},toeEnds{-1,-1};
    for(int side=0;side<2;++side)
    {
        if(footIK[size_t(side)]<0)continue;
        const std::string s=side==0?"left":"right";const std::wstring j=side==0?L"左":L"右";
        RigBone parent;parent.position=description.bones[size_t(foot[size_t(side)])].position;
        // Match the reference MMD foot-IK parent pivot just above the floor.
        parent.position.y=.1f;footParents[size_t(side)]=int(description.bones.size());description.bones.push_back(parent);
        description.semanticBones[s+"FootIKParent"]=footParents[size_t(side)];
        description.semanticBones[s+"FootIK"]=footIK[size_t(side)];
        description.boneAliases[j+L"足IK親"]=footParents[size_t(side)];
        description.boneAliases[j+L"足IK"]=footIK[size_t(side)];
        const int toe=Bone(s+"Toe");
        if(toe>=0||footReference.contains(s))
        {
            RigBone target;
            if(footReference.contains(s))
            {
                // A native toe flexion joint need not be the MMD IK endpoint.
                // Evaluate the authored control geometry on a separate virtual
                // endpoint; the mapped toe keeps its native rest translation.
                const auto& reference=footReference.at(s);
                const Vec3 origin=description.bones[size_t(foot[size_t(side)])].position;
                const Vec3 endOffset=referenceOffset(reference,"toe");
                const Vec3 goalOffset=reference.contains("toeIK")?referenceOffset(reference,"toeIK"):endOffset;
                if(reference.contains("leg"))
                {
                    const auto& leg=reference.at("leg");auto& data=footReferences[size_t(side)];
                    const std::array<const char*,11> names{"root","center","groove","hip","thigh","calf","ankle",nullptr,"ikParent","ik",nullptr};
                    for(size_t i=0;i<names.size();++i)if(names[i])data.positions[i]=referenceOffset(leg,names[i],true);
                    data.positions[7]=data.positions[6]+endOffset;data.positions[10]=data.positions[6]+goalOffset;
                    if(Length(data.positions[5]-data.positions[4])<1e-5f||Length(data.positions[6]-data.positions[5])<1e-5f)
                        throw AssetError("MMD reference leg has a zero-length link");
                    if(leg.contains("iterations")&&!leg.at("iterations").is_number_integer())throw AssetError("MMD reference IK iterations must be an integer");
                    data.iterations=leg.value("iterations",40);data.rotationLimit=leg.value("rotationLimit",2.f);
                    if(data.iterations<0||data.iterations>4096||!std::isfinite(data.rotationLimit)||data.rotationLimit<0)
                        throw AssetError("MMD reference IK settings are invalid");
                    if(leg.contains("kneeLimit"))
                    {
                        const auto& limit=leg.at("kneeLimit");
                        if(!limit.is_array()||limit.size()!=2||!limit[0].is_number()||!limit[1].is_number())
                            throw AssetError("MMD reference knee limit requires two angles");
                        const float minimum=limit[0].get<float>(),maximum=limit[1].get<float>();
                        if(!std::isfinite(minimum)||!std::isfinite(maximum)||minimum>=maximum)
                            throw AssetError("MMD reference knee limits are invalid");
                        data.kneeLimit={-maximum,-minimum}; // Mirror the MMD X rotation into Saba.
                    }
                    data.enabled=true;
                }
                RigBone endpoint;endpoint.position=origin+endOffset;
                toeEnds[size_t(side)]=int(description.bones.size());description.bones.push_back(endpoint);
                description.semanticBones[s+"ToeIKEnd"]=toeEnds[size_t(side)];
                target.position=origin+goalOffset;
                target.IKTarget=toeEnds[size_t(side)];
            }
            else {target.position=description.bones[size_t(toe)].position;target.IKTarget=toe;}
            toeTargets[size_t(side)]=int(description.bones.size());description.bones.push_back(target);
            description.semanticBones[s+"ToeIK"]=toeTargets[size_t(side)];
            description.boneAliases[j+L"つま先ＩＫ"]=toeTargets[size_t(side)];
            description.boneAliases[j+L"つま先IK"]=toeTargets[size_t(side)];
        }
    }
    proxyBound.assign(description.bones.size(),false);
    auto bind=[&](int node,int parent) {
        if(node<0)return;
        if(node==parent)throw AssetError("humanoid motion maps a bone to its parent");
        proxyBound.at(size_t(node))=true;
        description.bones.at(size_t(node)).parent=parent;
    };
    bind(root,-1);bind(center,root);bind(groove,center);
    const int hips=Bone("hip");
    const Vec3 hipsPosition=description.bones[size_t(hips>=0?hips:root)].position;
    description.bones[size_t(center)].position=hipsPosition;
    description.bones[size_t(groove)].position=hipsPosition;
    // MMD lower and upper body are independent branches carried by the groove.
    // The native hierarchy remains unchanged; only the motion proxy uses this tree.
    bind(Bone("hip"),groove);bind(Bone("spine"),groove);
    const int spine=Bone("spine"),chest=Bone("spine2");
    bind(chest,spine>=0?spine:groove);
    const int torso=chest>=0?chest:spine>=0?spine:groove;
    bind(Bone("neck"),torso);bind(Bone("head"),Bone("neck")>=0?Bone("neck"):torso);
    for(const char* side:{"left","right"})
    {
        const std::string s=side;
        const int shoulder=Bone(s+"Shoulder"),arm=Bone(s+"UpperArm"),elbow=Bone(s+"ForeArm");
        const int hand=Bone(s+"Hand"),twist=Bone(s+"ArmTwist"),handTwist=Bone(s+"HandTwist");
        bind(shoulder,torso);bind(arm,shoulder>=0?shoulder:torso);bind(twist,arm);
        bind(elbow,twist>=0?twist:arm);bind(handTwist,elbow);bind(hand,handTwist>=0?handTwist:elbow);
        for(const char* finger:{"Index","Middle","Ring","Little","Thumb"})
        {
            int parent=hand;
            for(int joint=std::string(finger)=="Thumb"?0:1;joint<=(std::string(finger)=="Thumb"?2:3);++joint)
            {
                const int node=Bone(s+finger+std::to_string(joint));
                if(node>=0){bind(node,parent);parent=node;}
            }
        }
        const int thighBone=Bone(s+"Thigh"),calfBone=Bone(s+"Calf"),footBone=Bone(s+"Foot");
        bind(thighBone,Bone("hip"));bind(calfBone,thighBone);bind(footBone,calfBone);bind(Bone(s+"Toe"),footBone);
    }
    for(size_t side=0;side<2;++side)
        if(footParents[side]>=0)
        {
            bind(footParents[side],root);bind(footIK[side],footParents[side]);bind(toeTargets[side],footIK[side]);
            bind(toeEnds[side],foot[side]);
        }
    std::vector<int> visits(description.bones.size());
    std::function<void(int)> visit=[&](int node) {
        if(visits[size_t(node)]==2)return;
        if(visits[size_t(node)]==1)throw AssetError("cyclic humanoid motion mapping");
        visits[size_t(node)]=1;
        const int parent=description.bones[size_t(node)].parent;
        if(parent>=0)
        {
            if(!proxyBound.at(size_t(parent)))throw AssetError("humanoid motion has an unmapped parent");
            visit(parent);
        }
        proxyOrder.push_back(node);visits[size_t(node)]=2;
    };
    for(size_t i=0;i<proxyBound.size();++i)if(proxyBound[i])visit(int(i));
    for(int node:proxyOrder)if(size_t(node)<rest.size())proxyNativeOrder.push_back(node);
    auto depth=[&](int node) {
        int result=0;
        while(rest[size_t(node)].parent>=0){node=scene.ResolveNode(rest[size_t(node)].parent);++result;}
        return result;
    };
    std::stable_sort(proxyNativeOrder.begin(),proxyNativeOrder.end(),[&](int a,int b){return depth(a)<depth(b);});
    ValidateHumanoidScales();
}

void RigBridge::ValidateHumanoidScales() const
{
    std::vector<bool> checked(rest.size());
    for(int mapped:proxyNativeOrder)
        for(int node=mapped;node>=0;node=scene.nodes[size_t(node)].parent<0?-1:scene.ResolveNode(scene.nodes[size_t(node)].parent))
        {
            if(checked[size_t(node)])break;
            checked[size_t(node)]=true;const auto& transform=scene.nodes[size_t(node)];
            Vec3 scale=transform.scale;
            if(transform.matrixAuthored)
                scale={Length(TransformVector(transform.matrix,{1,0,0})),Length(TransformVector(transform.matrix,{0,1,0})),Length(TransformVector(transform.matrix,{0,0,1}))};
            if(!Finite(scale)||scale.x<=0||scale.y<=0||scale.z<=0||
               std::abs(scale.x-scale.y)>1e-5f*scale.x||std::abs(scale.x-scale.z)>1e-5f*scale.x)
                throw AssetError("humanoid motion requires positive uniform skeleton scale");
            if(transform.matrixAuthored)
            {
                const Mat4 trs=TRS(TransformPoint(transform.matrix,{}),RotationOf(transform.matrix),scale);
                for(size_t i=0;i<16;++i)if(std::abs(trs.v[i]-transform.matrix.v[i])>1e-4f)
                    throw AssetError("humanoid motion does not support mirrored or sheared skeleton transforms");
            }
        }
}

void RigBridge::ReadHumanoidPose(RigPose& pose,const std::vector<Mat4>& nativeWorld) const
{
    ValidateHumanoidScales();
    std::vector<Mat4> proxyWorld(description.bones.size());
    for(int node:proxyOrder)
    {
        const size_t n=size_t(node);const auto& bone=description.bones[n];const int parent=bone.parent;
        const Mat4 parentWorld=parent<0?Mat4{}:proxyWorld[size_t(parent)];
        const Vec3 restPosition=bone.position-(parent<0?Vec3{}:description.bones[size_t(parent)].position);
        if(n<rest.size()||bone.IKTarget>=0)
        {
            const size_t target=n<rest.size()?n:size_t(bone.IKTarget);
            if(target<rest.size())
            {
                const Quat rotation=Normalize(Conjugate(modelFrame)*RotationOf(nativeWorld[target])*Conjugate(worldRotation[target])*modelFrame);
                proxyWorld[n]=TRS(ToRig(TransformPoint(nativeWorld[target],{})),rotation,{1,1,1});
            }
            else
            {
                // Capture the virtual endpoint from its native ankle, including
                // animated roots and rest axes, so untouched FK still round trips.
                const auto& endpoint=description.bones[target];const size_t ankle=size_t(endpoint.parent);
                const Quat rotation=Normalize(Conjugate(modelFrame)*RotationOf(nativeWorld[ankle])*Conjugate(worldRotation[ankle])*modelFrame);
                proxyWorld[n]=TRS(ToRig(TransformPoint(nativeWorld[ankle],{})),rotation,{1,1,1})*
                              TRS(endpoint.position-description.bones[ankle].position,{}, {1,1,1});
            }
            const Mat4 local=Inverse(parentWorld)*proxyWorld[n];
            pose.boneKeys[n].rotation=RotationOf(local);
            pose.boneKeys[n].position=TransformPoint(local,{})-restPosition;
        }
        else proxyWorld[n]=parentWorld*TRS(restPosition,{}, {1,1,1});
    }
}

void RigBridge::ApplyHumanoidPose(const RigPose& pose,const std::array<bool,2>& preserveCapturedFk)
{
    ValidateHumanoidScales();
    std::vector<Mat4> proxyWorld(description.bones.size());
    for(int node:proxyOrder)
    {
        const size_t n=size_t(node);const auto& bone=description.bones[n];const int parent=bone.parent;
        const Vec3 restPosition=bone.position-(parent<0?Vec3{}:description.bones[size_t(parent)].position);
        const auto& key=pose.boneKeys[n];const Mat4 local=TRS(restPosition+key.position,key.rotation,{1,1,1});
        proxyWorld[n]=parent<0?local:proxyWorld[size_t(parent)]*local;
    }
    SolveHumanoidIk(pose,proxyWorld,preserveCapturedFk);
    // Match upstream's two stages: compute every desired native world transform
    // from the proxy plus its saved world rest orientation, then project through
    // the actual native parent. Rest orientations are never motion keyframes.
    const auto before=scene.WorldMatrices();std::vector<Mat4> targets(rest.size());
    for(int node:proxyNativeOrder)
    {
        const size_t n=size_t(node);
        const Quat rotation=Normalize(modelFrame*RotationOf(proxyWorld[n])*Conjugate(modelFrame)*worldRotation[n]);
        const Vec3 scale{Length(TransformVector(before[n],{1,0,0})),Length(TransformVector(before[n],{0,1,0})),Length(TransformVector(before[n],{0,0,1}))};
        targets[n]=TRS(ToNative(TransformPoint(proxyWorld[n],{})),rotation,scale);
    }
    for(int node:proxyNativeOrder)
    {
        const size_t n=size_t(node);const int parent=rest[n].parent;
        const Mat4 parentWorld=parent<0?Mat4{}:scene.WorldMatrices()[size_t(scene.ResolveNode(parent))];
        const Mat4 local=Inverse(parentWorld)*targets[n];auto& transform=scene.nodes[n];
        transform.position=TransformPoint(local,{});transform.rotation=RotationOf(local);
        // Motion controls position and rotation. Keep the validated native local
        // scale instead of accumulating matrix-decomposition roundoff each frame.
        transform.matrixAuthored=false;
    }
}

}
