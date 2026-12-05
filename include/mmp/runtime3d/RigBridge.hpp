// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Export.hpp>
#include "Scene.hpp"
#include "../third_party/json/json.hpp"
#include <array>
#include <map>
#include <string>
#include <vector>
namespace mmp
{
// Positions and offsets in the procedural model frame, in host units (one metre = 12.5).
struct RigBone
{
    Vec3 position{};
    int parent=-1, IKTarget=-1;
    Vec3 localAxisX{1,0,0},localAxisZ{0,0,1},fixAxis{1,0,0};
    bool localFrame=false,fixedAxis=false;
    bool IsLocalFrame() const{return localFrame;}
    bool IsFixAxis() const{return fixedAxis;}
};
struct RigVertex
{
    Vec3 position{};
    std::array<int,4> bone{-1,-1,-1,-1};
    std::array<float,4> weight{};
    bool rigid=false;
};
struct RigVertexMorphOffset{int vertex=-1;Vec3 offset{};};
struct RigGroupMorphOffset{int morph=-1;float ratio=1;};
struct RigMorph
{
    float sourceWeightScale=1;
    std::vector<RigVertexMorphOffset> vertexOffsets;
    std::vector<RigGroupMorphOffset> groupOffsets;
};
struct RigDescription
{
    std::vector<RigBone> bones;
    std::vector<RigVertex> vertices;
    std::vector<RigMorph> morphs;
    // Standard motion aliases, separate from the original asset node and morph names.
    std::map<std::wstring,int> boneAliases,morphAliases;
    std::map<std::string,int> semanticBones;
};
struct RigBoneKey{Quat rotation{};Vec3 position{};bool ikEnabled=true;};
struct RigMorphKey{float value=0;bool active=true;};
struct RigPose
{
    std::vector<RigBoneKey> boneKeys;
    std::vector<RigMorphKey> morphKeys;
};
class MMP_RUNTIME_API RigBridge
{
  public:
    static constexpr float HostUnitsPerMetre=12.5f;
    explicit RigBridge(Scene& scene,const nlohmann::json& rigProfile=nlohmann::json::object(),
                       const RigDescription* originalRig=nullptr);
    const RigDescription& Description() const{return description;}
    RigPose ReadPose() const;
    void ApplyPose(const RigPose& pose);
    int Bone(const std::string& semantic) const;
    bool CanWalk() const{return canWalk;}
    bool CanSit() const{return canSit;}
    Vec3 NativeToHost(Vec3 value) const{return ToRig(value);}
    Vec3 HostToNative(Vec3 value) const{return ToNative(value);}
    Mat4 HostTransform() const{return TRS({},Conjugate(modelFrame),{HostUnitsPerMetre,HostUnitsPerMetre,HostUnitsPerMetre});}
  private:
    struct MorphBinding{size_t primitive=0,target=0;int key=-1;};
    bool original = false;
    Scene& scene;
    RigDescription description;
    std::vector<Node> rest;
    std::vector<Mat4> restWorld;
    std::vector<Quat> worldRotation;
    std::vector<MorphBinding> morphBindings;
    int root=-1,center=-1,groove=-1;
    std::array<int,2> thigh{-1,-1},calf{-1,-1},foot{-1,-1},footIK{-1,-1};
    bool canWalk=false,canSit=false;
    Quat modelFrame{};
    bool humanoidMotion=false;
    std::vector<bool> proxyBound;
    std::vector<int> proxyOrder,proxyNativeOrder;
    struct FootReference
    {
        // MMD rest positions: root, center, groove, hip, thigh, calf, ankle,
        // toe endpoint, IK parent, ankle goal, toe goal.
        std::array<Vec3,11> positions{};
        std::array<float,2> kneeLimit{.008726646f,3.141592654f};
        int iterations=40;
        float rotationLimit=2;
        bool enabled=false;
    };
    std::array<FootReference,2> footReferences{};
    Vec3 ToRig(Vec3 value) const;
    Vec3 ToNative(Vec3 value) const;
    void SolveLeg(int side,const RigPose& pose);
    void InitializeHumanoidMotion(const nlohmann::json&);
    void ReadHumanoidPose(RigPose&,const std::vector<Mat4>&) const;
    void ApplyHumanoidPose(const RigPose&,const std::array<bool,2>& preserveCapturedFk);
    void ValidateHumanoidScales() const;
    void SolveHumanoidIk(const RigPose&,std::vector<Mat4>&,const std::array<bool,2>& preserveCapturedFk) const;
    bool SolveReferenceFoot(size_t side,const RigPose&,Mat4& ankleWorld,Vec3& toeAim) const;
};
} // namespace mmp
