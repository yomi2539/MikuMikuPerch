// SPDX-License-Identifier: GPL-3.0-only
#include <mmp/runtime3d/RigBridge.hpp>
#include <algorithm>
#include <set>
#include <limits>
namespace mmp
{
namespace
{
std::wstring Wide(const std::string& s)
{
    std::wstring out;
    for(size_t i=0;i<s.size();)
    {
        unsigned char c=static_cast<unsigned char>(s[i++]);unsigned cp=c,n=0;
        if(c>=0xf0){cp=c&7;n=3;}else if(c>=0xe0){cp=c&15;n=2;}else if(c>=0xc0){cp=c&31;n=1;}
        if(i+n>s.size())throw AssetError("invalid rig name UTF-8");
        while(n--){unsigned char v=static_cast<unsigned char>(s[i++]);if((v&0xc0)!=0x80)throw AssetError("invalid rig name UTF-8");cp=(cp<<6)|(v&63);}
        if constexpr(sizeof(wchar_t)==2){if(cp>0xffff){cp-=0x10000;out.push_back(wchar_t(0xd800+(cp>>10)));out.push_back(wchar_t(0xdc00+(cp&1023)));continue;}}
        out.push_back(wchar_t(cp));
    }
    return out;
}
bool Finite(Quat q){return std::isfinite(q.x)&&std::isfinite(q.y)&&std::isfinite(q.z)&&std::isfinite(q.w)&&q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w>1e-10f;}
int Resolve(const Scene& scene,const nlohmann::json& selector)
{
    if(selector.is_number_integer()||selector.contains("nodeIndex"))
    {
        int n=selector.is_number_integer()?selector.get<int>():selector.at("nodeIndex").get<int>();
        if(n<0||size_t(n)>=scene.nodes.size())throw AssetError("rig nodeIndex outside scene");
        return scene.ResolveNode(n);
    }
    std::string key=selector.is_string()?selector.get<std::string>():selector.value("path",std::string{});
    if(key.empty())throw AssetError("rig selector needs nodeIndex or path");
    const std::string part=selector.is_object()?selector.value("part",std::string{}):std::string{};
    std::set<int> found;
    for(size_t i=0;i<scene.nodes.size();++i)
    {
        const auto& n=scene.nodes[i];if(!part.empty()&&n.part!=part)continue;
        if(n.path==key||n.sourcePath==key||n.name==key)found.insert(scene.ResolveNode(int(i)));
    }
    if(found.size()!=1)throw AssetError(found.empty()?"rig selector does not resolve":"ambiguous rig selector");
    return *found.begin();
}
int Common(const Scene& scene,std::initializer_list<const char*> names)
{
    std::set<int> found;
    for(size_t i=0;i<scene.nodes.size();++i)for(const auto* name:names)
        if(scene.nodes[i].name==name && scene.Active(int(i)))found.insert(scene.ResolveNode(int(i)));
    if(found.size()>1)throw AssetError("ambiguous native rig bone name");
    return found.empty()?-1:*found.begin();
}
}
Vec3 RigBridge::ToRig(Vec3 v) const{return Rotate(Conjugate(modelFrame),v)*HostUnitsPerMetre;}
Vec3 RigBridge::ToNative(Vec3 v) const{return Rotate(modelFrame,v)/HostUnitsPerMetre;}
int RigBridge::Bone(const std::string& semantic) const
{
    auto i=description.semanticBones.find(semantic);return i==description.semanticBones.end()?-1:i->second;
}
RigBridge::RigBridge(Scene& value,const nlohmann::json& profile, const RigDescription* originalRig):scene(value)
{
    if (originalRig)
    {
        original = true;
        description = *originalRig;
        modelFrame = {0, 1, 0, 0};
        canSit = Bone("hip") >= 0 && Bone("spine") >= 0;
        canWalk = canSit && Bone("leftFoot") >= 0 && Bone("rightFoot") >= 0;
        return;
    }
    if(!profile.is_object())throw AssetError("rig profile is not an object");
    Scene baseline(scene.model);rest=baseline.nodes;restWorld=baseline.WorldMatrices();
    if(scene.nodes.size()!=rest.size())throw AssetError("rig scene topology differs from its rest model");
    for(size_t i=0;i<rest.size();++i)
    {
        if(rest[i].matrixAuthored)
        {
            auto& n=rest[i];n.position=TransformPoint(n.matrix,{});n.rotation=RotationOf(n.matrix);
            n.scale={Length(TransformVector(n.matrix,{1,0,0})),Length(TransformVector(n.matrix,{0,1,0})),Length(TransformVector(n.matrix,{0,0,1}))};
            const auto check=TRS(n.position,n.rotation,n.scale);
            for(size_t k=0;k<16;++k)if(std::abs(check.v[k]-n.matrix.v[k])>1e-4f)throw AssetError("rig requires a decomposable rest transform");
            n.matrixAuthored=false;
        }
    }
    const auto bones=profile.value("bones",nlohmann::json::object());
    auto bind=[&](const std::string& semantic,std::initializer_list<const char*> common){int n=bones.contains(semantic)?Resolve(baseline,bones.at(semantic)):Common(baseline,common);if(n>=0)description.semanticBones[semantic]=n;return n;};
    root=bind("root",{"Root","Position"});
    if(root<0){std::set<int> roots;for(size_t i=0;i<rest.size();++i)if(rest[i].parent<0&&rest[i].alias<0)roots.insert(int(i));if(roots.size()==1){root=*roots.begin();description.semanticBones["root"]=root;}}
    bind("hip",{"Hip","Hips"});bind("spine",{"Spine","Spine1"});bind("spine2",{"Spine2","Chest"});bind("neck",{"Neck"});bind("head",{"Head"});
    for(int side=0;side<2;++side)
    {
        std::string s=side==0?"left":"right";
        if(side==0){thigh[0]=bind(s+"Thigh",{"L_Thigh","LeftUpLeg"});calf[0]=bind(s+"Calf",{"L_Calf","LeftLeg"});foot[0]=bind(s+"Foot",{"L_Foot","LeftFoot"});
            bind(s+"Shoulder",{"L_Shoulder"});bind(s+"UpperArm",{"L_UpperArm","LeftArm"});bind(s+"ForeArm",{"L_ForeArm","L_Forearm","LeftForeArm"});bind(s+"Hand",{"L_Hand","LeftHand"});bind(s+"Toe",{"L_Toe","LeftToeBase"});}
        else{thigh[1]=bind(s+"Thigh",{"R_Thigh","RightUpLeg"});calf[1]=bind(s+"Calf",{"R_Calf","RightLeg"});foot[1]=bind(s+"Foot",{"R_Foot","RightFoot"});
            bind(s+"Shoulder",{"R_Shoulder"});bind(s+"UpperArm",{"R_UpperArm","RightArm"});bind(s+"ForeArm",{"R_ForeArm","R_Forearm","RightForeArm"});bind(s+"Hand",{"R_Hand","RightHand"});bind(s+"Toe",{"R_Toe","RightToeBase"});}
        for(const auto& suffix:{"ArmTwist","HandTwist","Index1","Index2","Index3","Middle1","Middle2","Middle3","Ring1","Ring2","Ring3","Little1","Little2","Little3","Thumb0","Thumb1","Thumb2"})
            if(bones.contains(s+suffix))description.semanticBones[s+suffix]=Resolve(baseline,bones.at(s+suffix));
    }
    if(profile.contains("modelFrame"))
    {
        const auto& q=profile.at("modelFrame");if(!q.is_array()||q.size()!=4)throw AssetError("rig modelFrame must be a quaternion");
        modelFrame={q[0].get<float>(),q[1].get<float>(),q[2].get<float>(),q[3].get<float>()};if(!Finite(modelFrame))throw AssetError("invalid rig modelFrame");modelFrame=Normalize(modelFrame);
    }
    else if(thigh[0]>=0&&thigh[1]>=0)
    {
        Vec3 across=TransformPoint(restWorld[size_t(thigh[0])],{})-TransformPoint(restWorld[size_t(thigh[1])],{});across.y=0;
        if(Length(across)<1e-5f)throw AssetError("rig left and right hips do not define a model frame");
        modelFrame=AxisAngle({0,1,0},std::atan2(-across.z,across.x));
    }
    description.bones.resize(rest.size());worldRotation.resize(rest.size());
    for(size_t i=0;i<rest.size();++i)
    {
        auto& b=description.bones[i];b.position=ToRig(TransformPoint(restWorld[i],{}));b.parent=rest[i].parent<0?-1:baseline.ResolveNode(rest[i].parent);
        worldRotation[i]=RotationOf(restWorld[i]);b.localFrame=true;b.localAxisX=Rotate(Conjugate(modelFrame)*worldRotation[i],{1,0,0});b.localAxisZ=Rotate(Conjugate(modelFrame)*worldRotation[i],{0,0,1});
    }
    auto alias=[&](const std::wstring& name,const std::string& semantic){int n=Bone(semantic);if(n>=0)description.boneAliases[name]=n;};
    alias(L"下半身","hip");alias(L"上半身","spine");alias(L"上半身2","spine2");alias(L"首","neck");alias(L"頭","head");
    canSit=root>=0&&Bone("hip")>=0&&Bone("spine")>=0;
    if(root>=0)
    {
        center=int(description.bones.size());description.bones.push_back({});groove=int(description.bones.size());description.bones.push_back({});description.bones[size_t(groove)].parent=center;
        description.boneAliases[L"センター"]=center;description.boneAliases[L"グルーブ"]=groove;
    }
    canWalk=canSit;
    for(int side=0;side<2;++side)
    {
        std::string s=side==0?"left":"right";std::wstring j=side==0?L"左":L"右";
        alias(j+L"足",s+"Thigh");alias(j+L"ひざ",s+"Calf");alias(j+L"足首",s+"Foot");alias(j+L"肩",s+"Shoulder");alias(j+L"腕",s+"UpperArm");alias(j+L"ひじ",s+"ForeArm");alias(j+L"手首",s+"Hand");alias(j+L"腕捩",s+"ArmTwist");alias(j+L"手捩",s+"HandTwist");alias(j+L"つま先",s+"Toe");
        const wchar_t* digits[]={L"１",L"２",L"３"};const char* names[]={"Index","Middle","Ring","Little"};const wchar_t* fingers[]={L"人指",L"中指",L"薬指",L"小指"};
        for(int f=0;f<4;++f)for(int k=0;k<3;++k)alias(j+fingers[f]+digits[k],s+names[f]+std::to_string(k+1));
        alias(j+L"親指０",s+"Thumb0");alias(j+L"親指１",s+"Thumb1");alias(j+L"親指２",s+"Thumb2");
        bool chain=thigh[side]>=0&&calf[side]>=0&&foot[side]>=0;
        if(chain)
        {
            // The knee and foot must actually descend through this chain, including twist helpers.
            auto below=[&](int child,int ancestor){for(size_t visits=0;child>=0&&visits<rest.size();++visits){child=baseline.ResolveNode(child);if(child==ancestor)return true;child=rest[size_t(child)].parent;}return false;};
            if(!below(calf[side],thigh[side])||!below(foot[side],calf[side]))throw AssetError("rig leg mapping is not a two-bone chain");
            if(Length(description.bones[size_t(calf[side])].position-description.bones[size_t(thigh[side])].position)<1e-5f||Length(description.bones[size_t(foot[side])].position-description.bones[size_t(calf[side])].position)<1e-5f)throw AssetError("zero-length rig leg");
            footIK[side]=int(description.bones.size());RigBone target;target.position=description.bones[size_t(foot[side])].position;target.IKTarget=foot[side];description.bones.push_back(target);description.boneAliases[j+L"足ＩＫ"]=footIK[side];
        }
        canWalk=canWalk&&chain;
    }
    Scene geometry(scene.model);for(auto& weights:geometry.morphWeights)std::fill(weights.begin(),weights.end(),0.f);
    std::map<std::string,std::vector<int>> morphNames;
    for(size_t pi=0;pi<scene.model->primitives.size();++pi)
    {
        const auto& p=scene.model->primitives[pi];const auto vertices=geometry.Deform(pi);size_t base=description.vertices.size();
        for(size_t vi=0;vi<vertices.size();++vi)
        {
            RigVertex v;v.position=ToRig(vertices[vi].position);v.weight=p.vertices[vi].weights;v.rigid=p.joints.empty();
            if(v.rigid){v.bone[0]=baseline.ResolveNode(p.node);v.weight[0]=1;}
            else for(size_t k=0;k<4;++k)if(v.weight[k]>0){size_t joint=p.vertices[vi].joints[k];if(joint>=p.joints.size())throw AssetError("rig vertex references missing joint");v.bone[k]=baseline.ResolveNode(p.joints[joint]);}
            description.vertices.push_back(v);
        }
        for(size_t t=0;t<p.morphs.size();++t)
        {
            int key=int(description.morphs.size());RigMorph morph;const auto& target=p.morphs[t];
            if(!std::isfinite(target.fullWeight)||target.fullWeight<=0)throw AssetError("invalid rig morph full weight");
            morph.sourceWeightScale=100/target.fullWeight;
            for(size_t vi=0;vi<target.positions.size();++vi)
            {
                Vec3 offset{};if(p.joints.empty())offset=TransformVector(restWorld[size_t(baseline.ResolveNode(p.node))],target.positions[vi]);
                else for(size_t k=0;k<4;++k)if(p.vertices.at(vi).weights[k]>0){size_t slot=p.vertices[vi].joints[k];offset+=TransformVector(restWorld.at(size_t(p.joints.at(slot)))*p.inverseBind.at(slot),target.positions[vi])*p.vertices[vi].weights[k];}
                if(Length(offset)>0)morph.vertexOffsets.push_back({int(base+vi),ToRig(offset)});
            }
            description.morphs.push_back(std::move(morph));morphBindings.push_back({pi,t,key});morphNames[target.name].push_back(key);
        }
    }
    const auto mappings=profile.value("morphs",nlohmann::json::object());
    auto morphAlias=[&](const char* semantic,std::initializer_list<const char*> common,std::initializer_list<const wchar_t*> aliases)
    {
        std::string name;if(mappings.contains(semantic)){if(!mappings.at(semantic).is_string())throw AssetError("rig morph mapping must name a channel");name=mappings.at(semantic).get<std::string>();}
        else for(const auto* n:common)if(morphNames.contains(n)){name=n;break;}
        if(name.empty())return;
        auto found=morphNames.find(name);if(found==morphNames.end())throw AssetError("rig morph mapping does not resolve");
        int key=found->second.front();if(found->second.size()>1||std::abs(description.morphs[size_t(key)].sourceWeightScale-1)>.00001f){key=int(description.morphs.size());RigMorph group;for(int child:found->second)group.groupOffsets.push_back({child,description.morphs[size_t(child)].sourceWeightScale});description.morphs.push_back(std::move(group));}
        for(const auto* aliasName:aliases)description.morphAliases[aliasName]=key;
    };
    for(const auto& [name,keys]:morphNames)if(keys.size()==1)description.morphAliases.emplace(Wide(name),keys.front());
    morphAlias("blink",{"blink","Blink","EyeClose"},{L"まばたき",L"blink"});
    morphAlias("smileEyes",{"SmileEyes"},{L"笑い"});
    morphAlias("smileMouth",{"SmileMouth"},{L"にやり"});
    morphAlias("wink",{"Wink"},{L"ウィンク"});
    morphAlias("mouthOpen",{"MouthOpen"},{L"あ"});
    morphAlias("mouthI",{"MouthI"},{L"い"});morphAlias("mouthU",{"MouthU"},{L"う"});
    morphAlias("mouthE",{"MouthE"},{L"え"});morphAlias("mouthO",{"MouthO"},{L"お"});morphAlias("mouthN",{"MouthN"},{L"ん"});
    morphAlias("serious",{"Serious"},{L"真面目"});
    morphAlias("surprise",{"Surprise"},{L"びっくり"});
    morphAlias("troubled",{"Troubled"},{L"困る"});morphAlias("angry",{"Angry"},{L"怒り"});
    humanoidMotion=profile.value("humanoidMotion",false);
    if(humanoidMotion)InitializeHumanoidMotion(profile);
}
RigPose RigBridge::ReadPose() const
{
    RigPose pose;pose.boneKeys.resize(description.bones.size());pose.morphKeys.resize(description.morphs.size());
    if (original) return pose;
    const auto world=scene.WorldMatrices();
    for(size_t i=0;i<rest.size();++i)
    {
        if(rest[i].alias>=0)continue;
        const auto& n=scene.nodes[i];Quat rotation=n.matrixAuthored?RotationOf(n.matrix):n.rotation;Vec3 position=n.matrixAuthored?TransformPoint(n.matrix,{}):n.position;
        Quat delta=Conjugate(rest[i].rotation)*rotation;pose.boneKeys[i].rotation=Normalize(Conjugate(modelFrame)*worldRotation[i]*delta*Conjugate(worldRotation[i])*modelFrame);
        Mat4 parent=rest[i].parent<0?Mat4{}:restWorld[size_t(scene.ResolveNode(rest[i].parent))];pose.boneKeys[i].position=ToRig(TransformVector(parent,position-rest[i].position));
    }
    for(int side=0;side<2;++side)if(footIK[side]>=0)
    {
        size_t f=size_t(foot[side]),key=size_t(footIK[side]);pose.boneKeys[key].position=ToRig(TransformPoint(world[f],{})-TransformPoint(restWorld[f],{}));
        pose.boneKeys[key].rotation=Normalize(Conjugate(modelFrame)*RotationOf(world[f])*Conjugate(worldRotation[f])*modelFrame);
    }
    if(humanoidMotion)ReadHumanoidPose(pose,world);
    for(auto& key:pose.morphKeys)key.active=false;
    for(const auto& b:morphBindings){pose.morphKeys[size_t(b.key)]={scene.morphWeights.at(b.primitive).at(b.target),true};}
    return pose;
}
void RigBridge::ApplyPose(const RigPose& pose)
{
    if(pose.boneKeys.size()!=description.bones.size()||pose.morphKeys.size()!=description.morphs.size())throw AssetError("rig pose size mismatch");
    for(const auto& k:pose.boneKeys)if(!Finite(k.position)||!Finite(k.rotation))throw AssetError("non-finite rig pose");
    for(const auto& k:pose.morphKeys)if(!std::isfinite(k.value))throw AssetError("non-finite rig morph");
    if(humanoidMotion)ValidateHumanoidScales();
    // A captured native FK pose must round trip exactly. Check before mutating
    // the scene so a VMD-authored knee twist cannot masquerade as captured FK.
    std::array<bool,2> preserveCapturedFk{};RigPose captured;
    if(humanoidMotion)for(size_t side=0;side<2;++side)
    {
        if(footIK[side]<0||!pose.boneKeys[size_t(footIK[side])].ikEnabled)continue;
        const auto knee=Normalize(pose.boneKeys[size_t(calf[side])].rotation);
        if(knee.y*knee.y+knee.z*knee.z<1e-10f)continue;
        if(captured.boneKeys.empty())captured=ReadPose();
        preserveCapturedFk[side]=true;
        for(int node=calf[side];node>=0;node=description.bones[size_t(node)].parent)
        {
            const auto& key=pose.boneKeys[size_t(node)];const auto& native=captured.boneKeys[size_t(node)];
            const auto a=Normalize(key.rotation),b=Normalize(native.rotation);
            // Dot products lose sensitivity near identity and can hide small
            // per-frame authored rotations that accumulate into a knee twist.
            const float sign=a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w<0?-1.f:1.f;
            const float rotationChange=std::max({std::abs(a.x-sign*b.x),std::abs(a.y-sign*b.y),
                                                std::abs(a.z-sign*b.z),std::abs(a.w-sign*b.w)});
            if(rotationChange>1e-6f||Length(key.position-native.position)>1e-5f)
            {preserveCapturedFk[side]=false;break;}
        }
    }
    for(size_t i=0;i<rest.size();++i)
    {
        if(rest[i].alias>=0)continue;
        auto& n=scene.nodes[i];const auto& k=pose.boneKeys[i];
        if(humanoidMotion&&n.matrixAuthored)
            n.scale={Length(TransformVector(n.matrix,{1,0,0})),Length(TransformVector(n.matrix,{0,1,0})),Length(TransformVector(n.matrix,{0,0,1}))};
        n.rotation=Normalize(rest[i].rotation*Conjugate(worldRotation[i])*modelFrame*k.rotation*Conjugate(modelFrame)*worldRotation[i]);
        Mat4 parent=rest[i].parent<0?Mat4{}:restWorld[size_t(scene.ResolveNode(rest[i].parent))];n.position=rest[i].position+TransformVector(Inverse(parent),ToNative(k.position));n.matrixAuthored=false;
    }
    if(humanoidMotion)ApplyHumanoidPose(pose,preserveCapturedFk);
    else if(root>=0)
    {
        Vec3 shift=ToNative(pose.boneKeys[size_t(center)].position+pose.boneKeys[size_t(groove)].position);
        const int parent=scene.nodes[size_t(root)].parent;Mat4 worldParent=parent<0?Mat4{}:scene.WorldMatrices()[size_t(scene.ResolveNode(parent))];scene.nodes[size_t(root)].position+=TransformVector(Inverse(worldParent),shift);
    }
    if(!humanoidMotion)for(int side=0;side<2;++side)if(footIK[side]>=0&&pose.boneKeys[size_t(footIK[side])].ikEnabled)SolveLeg(side,pose);
    std::vector<float> weights(description.morphs.size());for(size_t i=0;i<weights.size();++i)weights[i]=pose.morphKeys[i].value;
    for(size_t i=0;i<description.morphs.size();++i)if(pose.morphKeys[i].active)for(const auto& offset:description.morphs[i].groupOffsets)weights.at(size_t(offset.morph))=std::max(weights.at(size_t(offset.morph)),pose.morphKeys[i].value*offset.ratio);
    for(const auto& b:morphBindings)scene.morphWeights.at(b.primitive).at(b.target)=weights[size_t(b.key)];
}
void RigBridge::SolveLeg(int side,const RigPose& pose)
{
    const int h=thigh[side],k=calf[side],f=foot[side];auto world=scene.WorldMatrices();
    Vec3 hip=TransformPoint(world[size_t(h)],{}),knee=TransformPoint(world[size_t(k)],{}),ankle=TransformPoint(world[size_t(f)],{});
    const float a=Length(knee-hip),b=Length(ankle-knee);if(a<1e-6f||b<1e-6f)throw AssetError("zero-length posed rig leg");
    Vec3 target=TransformPoint(restWorld[size_t(f)],{})+ToNative(pose.boneKeys[size_t(footIK[side])].position);
    Vec3 direction=Normalize(target-hip,{0,-1,0});float d=std::clamp(Length(target-hip),std::abs(a-b)+1e-6f,a+b);
    // Recover the authored bend plane before aiming at the new target. Projecting
    // the thigh directly onto the target plane can switch knees to the other side.
    const Vec3 currentDirection=Normalize(ankle-hip,{0,-1,0});
    Vec3 bend=knee-hip-currentDirection*Dot(knee-hip,currentDirection);
    const int pelvis=Bone("hip");
    const Quat facing=pelvis<0?modelFrame:Normalize(RotationOf(world[size_t(pelvis)])*Conjugate(worldRotation[size_t(pelvis)])*modelFrame);
    if(Length(bend)<a*1e-4f)bend=Rotate(facing,{0,0,-1});
    Vec3 pole=bend-direction*Dot(bend,direction);
    if(Length(pole)<1e-6f)
    {
        const Vec3 front=Rotate(facing,{0,0,-1});pole=front-direction*Dot(front,direction);
        if(Length(pole)<1e-6f){const Vec3 up=Rotate(facing,{0,1,0});pole=up-direction*Dot(up,direction);}
    }
    pole=Normalize(pole,{1,0,0});float along=(a*a+d*d-b*b)/(2*d),out=std::sqrt(std::max(0.f,a*a-along*along));Vec3 desiredKnee=hip+direction*along+pole*out;
    auto aim=[&](int node,Vec3 from,Vec3 to){Quat q=Normalize(FromTo(from,to)*RotationOf(world[size_t(node)]));int p=scene.nodes[size_t(node)].parent;Quat parent=p<0?Quat{}:RotationOf(world[size_t(scene.ResolveNode(p))]);scene.nodes[size_t(node)].rotation=Normalize(Conjugate(parent)*q);scene.nodes[size_t(node)].matrixAuthored=false;};
    aim(h,knee-hip,desiredKnee-hip);world=scene.WorldMatrices();knee=TransformPoint(world[size_t(k)],{});ankle=TransformPoint(world[size_t(f)],{});aim(k,ankle-knee,target-knee);world=scene.WorldMatrices();
    const Quat wanted=Normalize(modelFrame*pose.boneKeys[size_t(footIK[side])].rotation*Conjugate(modelFrame)*worldRotation[size_t(f)]);int p=scene.nodes[size_t(f)].parent;Quat parent=p<0?Quat{}:RotationOf(world[size_t(scene.ResolveNode(p))]);scene.nodes[size_t(f)].rotation=Normalize(Conjugate(parent)*wanted);
}
}
