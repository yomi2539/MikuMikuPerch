// SPDX-License-Identifier: GPL-3.0-only
#include "Test.hpp"
#include <mmp/runtime3d/RigBridge.hpp>
using namespace mmp;
namespace
{
Model Skeleton()
{
    Model m;
    auto add=[&](const char* name,int parent,Vec3 p){Node n;n.name=name;n.path=name;n.parent=parent;n.position=p;m.nodes.push_back(n);};
    add("Root",-1,{}); add("Hip",0,{0,2,0}); add("Spine",1,{0,.5f,0});
    add("Neck",2,{0,.5f,0}); add("Head",3,{0,.25f,0});
    add("L_Thigh",1,{.5f,0,0}); add("L_Calf",5,{0,-1,0}); add("L_Foot",6,{0,-1,0});
    add("R_Thigh",1,{-.5f,0,0}); add("R_Calf",8,{0,-1,0}); add("R_Foot",9,{0,-1,0});
    add("L_UpperArm",2,{.5f,.2f,0}); add("L_ForeArm",11,{1,0,0}); add("L_Hand",12,{1,0,0});
    add("R_UpperArm",2,{-.5f,.2f,0}); add("R_ForeArm",14,{-1,0,0}); add("R_Hand",15,{-1,0,0});
    return m;
}
void Near(Vec3 a,Vec3 b){NEAR(a.x,b.x);NEAR(a.y,b.y);NEAR(a.z,b.z);}
void Near(Quat a,Quat b){if(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w<0)b={-b.x,-b.y,-b.z,-b.w};NEAR(a.x,b.x);NEAR(a.y,b.y);NEAR(a.z,b.z);NEAR(a.w,b.w);}
}
RUNTIME_TEST(RigResolvesProfileAndAliasesWithoutRenamingAssets)
{
    auto m=Skeleton(); m.nodes[4].name="SourceHead";m.nodes[4].path="Face/SourceHead";
    Node old=m.nodes[4];old.name="Head";old.path="Body/Head";old.alias=4;m.nodes.push_back(old);
    Scene scene(std::move(m)); RigBridge rig(scene,{{"bones",{{"head",{{"nodeIndex",17}}}}}});
    CHECK(rig.Bone("head")==4);CHECK(scene.nodes[4].name=="SourceHead");CHECK(rig.CanWalk());CHECK(rig.CanSit());
    CHECK(rig.Description().boneAliases.at(L"左足")==5);
}
RUNTIME_TEST(RigBindPoseReadApplyIsIdentity)
{
    Scene scene(Skeleton());RigBridge rig(scene);const auto before=scene.WorldMatrices();const auto pose=rig.ReadPose();CHECK(pose.boneKeys.size()==21);rig.ApplyPose(pose);const auto after=scene.WorldMatrices();
    for(size_t n=0;n<before.size();++n)for(size_t i=0;i<16;++i)NEAR(before[n].v[i],after[n].v[i]);
}
RUNTIME_TEST(RigNonidentityRestRotationUsesModelAxesAndRoundTrips)
{
    auto m=Skeleton();m.nodes[2].rotation=AxisAngle({0,0,1},1.57079632679f);m.nodes[3].rotation=AxisAngle({0,1,0},.4f);
    Scene scene(std::move(m));RigBridge rig(scene);auto pose=rig.ReadPose();const int head=rig.Bone("head");
    CHECK(head==4);CHECK(pose.boneKeys.size()==21);
    pose.boneKeys[size_t(head)].rotation=AxisAngle({1,0,0},.3f);rig.ApplyPose(pose);
    const auto restored=rig.ReadPose();Near(restored.boneKeys[size_t(head)].rotation,AxisAngle({1,0,0},.3f));
    const Quat restParent=Normalize(scene.model->nodes[2].rotation*scene.model->nodes[3].rotation);
    const Quat expected=Conjugate(restParent)*AxisAngle({1,0,0},.3f)*restParent*scene.model->nodes[4].rotation;
    Near(scene.nodes[size_t(head)].rotation,expected);
}
RUNTIME_TEST(RigTranslationCrossesTheMetreBoundaryOnce)
{
    Scene scene(Skeleton());RigBridge rig(scene);auto pose=rig.ReadPose();int center=rig.Description().boneAliases.at(L"センター");
    pose.boneKeys[size_t(center)].position={12.5f,0,0};
    for(auto alias:{L"左足ＩＫ",L"右足ＩＫ"})pose.boneKeys[size_t(rig.Description().boneAliases.at(alias))].position.x=12.5f;
    rig.ApplyPose(pose);const auto world=scene.WorldMatrices();Near(TransformPoint(world[0],{}),{1,0,0});Near(TransformPoint(world[7],{}),{1.5f,0,0});
    NEAR(rig.Description().bones[1].position.y,25.f);
}
RUNTIME_TEST(RigTwoBoneLegReachesTargetAndPreservesLengths)
{
    Scene scene(Skeleton());RigBridge rig(scene);auto pose=rig.ReadPose();int ik=rig.Description().boneAliases.at(L"左足ＩＫ");
    pose.boneKeys[size_t(ik)].position={0,12.5f,-12.5f};rig.ApplyPose(pose);const auto w=scene.WorldMatrices();
    Vec3 hip=TransformPoint(w[5],{}),knee=TransformPoint(w[6],{}),foot=TransformPoint(w[7],{});
    Near(foot,{.5f,1,-1});NEAR(Length(knee-hip),1);NEAR(Length(foot-knee),1);
}
RUNTIME_TEST(RigStraightLegBendsForwardWhenFootMovesForward)
{
    Scene scene(Skeleton());RigBridge rig(scene);auto pose=rig.ReadPose();
    pose.boneKeys[size_t(rig.Description().boneAliases.at(L"左足ＩＫ"))].position={0,12.5f,-12.5f};
    rig.ApplyPose(pose);const auto world=scene.WorldMatrices();
    Near(TransformPoint(world[6],{}),{.5f,2,-1});
    Near(TransformPoint(world[7],{}),{.5f,1,-1});
}
RUNTIME_TEST(RigStraightLegBendFollowsTurnedPelvis)
{
    Scene scene(Skeleton());RigBridge rig(scene);auto pose=rig.ReadPose();
    pose.boneKeys[1].rotation=AxisAngle({0,1,0},1.57079632679f);
    pose.boneKeys[size_t(rig.Description().boneAliases.at(L"左足ＩＫ"))].position={-18.75f,12.5f,-6.25f};
    rig.ApplyPose(pose);const auto world=scene.WorldMatrices();
    Near(TransformPoint(world[6],{}),{-1,2,-.5f});
    Near(TransformPoint(world[7],{}),{-1,1,-.5f});
}
RUNTIME_TEST(RigNearStraightLegBendsForwardInRotatedModelFrame)
{
    auto model=Skeleton();model.nodes[0].rotation=AxisAngle({0,1,0},.8f);
    model.nodes[6].position.z=-1e-7f;model.nodes[7].position.z=1e-7f;
    Scene scene(std::move(model));RigBridge rig(scene);auto pose=rig.ReadPose();
    pose.boneKeys[size_t(rig.Description().boneAliases.at(L"左足ＩＫ"))].position={0,12.5f,-12.5f};
    rig.ApplyPose(pose);const auto world=scene.WorldMatrices();
    Near(TransformPoint(world[6],{}),Rotate(scene.model->nodes[0].rotation,{.5f,2,-1}));
    Near(TransformPoint(world[7],{}),Rotate(scene.model->nodes[0].rotation,{.5f,1,-1}));
}
RUNTIME_TEST(RigBentLegKeepsAuthoredPlaneWhenTargetMoves)
{
    auto model=Skeleton();model.nodes[6].position.z=-.2f;model.nodes[7].position.z=.2f;
    Scene scene(std::move(model));RigBridge rig(scene);auto pose=rig.ReadPose();
    pose.boneKeys[size_t(rig.Description().boneAliases.at(L"左足ＩＫ"))].position={0,12.5f,-12.5f};
    rig.ApplyPose(pose);const auto world=scene.WorldMatrices();
    const auto hip=TransformPoint(world[5],{}),knee=TransformPoint(world[6],{}),foot=TransformPoint(world[7],{});
    CHECK(knee.z<foot.z);CHECK(knee.y>1.9f);Near(foot,{.5f,1,-1});
    NEAR(Length(knee-hip),std::sqrt(1.04f));NEAR(Length(foot-knee),std::sqrt(1.04f));
}
RUNTIME_TEST(RigBentLegPoseRoundTripsWithNonidentityRestTransforms)
{
    auto model=Skeleton();model.nodes[0].rotation=AxisAngle({0,1,0},.8f);
    model.nodes[5].rotation=AxisAngle({0,0,1},.15f);model.nodes[6].rotation=AxisAngle({1,0,0},-.2f);
    Scene scene(std::move(model));RigBridge rig(scene);
    scene.nodes[1].rotation=AxisAngle({0,1,0},.6f);
    scene.nodes[5].rotation=scene.nodes[5].rotation*AxisAngle({1,0,0},.7f);
    scene.nodes[6].rotation=scene.nodes[6].rotation*AxisAngle({1,0,0},-.8f);
    const auto before=scene.WorldMatrices();const auto pose=rig.ReadPose();rig.ApplyPose(pose);const auto after=scene.WorldMatrices();
    for(int node:{5,6,7})for(size_t i=0;i<16;++i)NEAR(before[size_t(node)].v[i],after[size_t(node)].v[i]);
}
RUNTIME_TEST(RigMissingChainsDisableCapabilitiesAndAmbiguousNamesFail)
{
    Model m;Node root;root.name="Root";m.nodes.push_back(root);Scene scene(std::move(m));RigBridge rig(scene);CHECK(!rig.CanWalk());CHECK(!rig.CanSit());
    auto duplicate=Skeleton();Node n=duplicate.nodes[4];n.path="Other/Head";duplicate.nodes.push_back(n);Scene bad(std::move(duplicate));bool threw=false;
    try{RigBridge ambiguous(bad);}catch(const AssetError&){threw=true;}CHECK(threw);
}
RUNTIME_TEST(RigMorphAliasesMapExpressionsAndPreserveSampledWeights)
{
    auto m=Skeleton();Primitive p;p.node=4;p.morphs.resize(1);p.morphs[0].name="EyeClose";p.morphWeights={.2f};m.primitives.push_back(p);
    Scene scene(std::move(m));RigBridge rig(scene,{{"morphs",{{"blink","EyeClose"}}}});auto pose=rig.ReadPose();
    int key=rig.Description().morphAliases.at(L"まばたき");NEAR(pose.morphKeys[size_t(key)].value,.2f);pose.morphKeys[size_t(key)].value=.7f;rig.ApplyPose(pose);NEAR(scene.morphWeights[0][0],.7f);
}
RUNTIME_TEST(RigIgnoresInactiveRemovedSkeletonAndExposesCoordinateBoundary)
{
    auto m=Skeleton();auto unused=m.nodes[4];unused.path="Unused/Head";unused.active=false;m.nodes.push_back(unused);
    Scene scene(std::move(m));RigBridge rig(scene);CHECK(rig.Bone("head")==4);
    Near(rig.NativeToHost({1,2,3}),{12.5f,25,37.5f});Near(rig.HostToNative({12.5f,25,37.5f}),{1,2,3});
    Near(TransformPoint(rig.HostTransform(),{1,2,3}),{12.5f,25,37.5f});
}
