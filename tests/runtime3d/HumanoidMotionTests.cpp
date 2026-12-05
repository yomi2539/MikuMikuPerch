#include "Test.hpp"
#include <mmp/runtime3d/RigBridge.hpp>
using namespace mmp;
namespace {
Model Humanoid() {
    Model model;
    auto add=[&](const char *name,int parent,Vec3 position,Quat rotation={}) {
        Node n;n.name=name;n.path=name;n.parent=parent;n.position=position;n.rotation=rotation;model.nodes.push_back(n);
    };
    add("Root",-1,{});add("Hip",0,{0,1,0});add("Waist",1,{0,.1f,0});
    add("Spine",2,{0,.2f,0});add("Neck",3,{0,.2f,0});add("Head",4,{0,.2f,0});
    add("L_Shoulder",3,{.1f,.15f,0});add("L_UpperArm",6,{.1f,0,0});
    add("L_ForeArm",7,{.3f,0,0});add("L_Hand",8,{.25f,0,0});
    return model;
}
void NearVector(Vec3 a,Vec3 b) {NEAR(a.x,b.x);NEAR(a.y,b.y);NEAR(a.z,b.z);}
}
RUNTIME_TEST(Humanoid_motion_uses_separate_pelvis_and_chest_branches)
{
    Scene scene(Humanoid());RigBridge rig(scene,{{"humanoidMotion",true}});
    auto pose=rig.ReadPose();pose.boneKeys[1].rotation=AxisAngle({0,1,0},1.57079632679f);
    pose.boneKeys[3].rotation=AxisAngle({0,1,0},1.25663706144f);
    rig.ApplyPose(pose);
    NearVector(Rotate(RotationOf(scene.WorldMatrices()[3]),{0,0,1}),{.95105652f,0,.30901699f});
    CHECK(rig.Description().bones[3].parent!=1);
}
RUNTIME_TEST(Humanoid_motion_projects_full_arm_chain_through_native_rest_axes)
{
    auto model=Humanoid();model.nodes[0].rotation=AxisAngle({0,1,0},.4f);
    model.nodes[1].rotation=AxisAngle({0,0,1},.2f);
    model.nodes[2].rotation=AxisAngle({1,0,0},-.3f);
    Scene scene(std::move(model));const auto rest=scene.WorldMatrices();
    const auto frame=AxisAngle({0,1,0},.4f);
    RigBridge rig(scene,{{"humanoidMotion",true},{"modelFrame",{frame.x,frame.y,frame.z,frame.w}}});
    auto pose=rig.ReadPose();
    const auto chest=AxisAngle({0,1,0},.9f),arm=AxisAngle({0,0,1},-.8f),elbow=AxisAngle({0,1,0},.3f);
    pose.boneKeys[1].rotation=AxisAngle({0,1,0},1.3f);
    pose.boneKeys[3].rotation=chest;pose.boneKeys[7].rotation=arm;pose.boneKeys[8].rotation=elbow;
    rig.ApplyPose(pose);const auto world=scene.WorldMatrices();
    const auto expected=frame*chest*arm*elbow*Conjugate(frame)*RotationOf(rest[9]);
    NearVector(Rotate(RotationOf(world[9]),{0,1,0}),Rotate(expected,{0,1,0}));
    NearVector(Rotate(RotationOf(world[9]),{1,0,0}),Rotate(expected,{1,0,0}));
}
RUNTIME_TEST(Humanoid_motion_round_trips_sampled_native_helpers_and_bone_positions)
{
    auto model=Humanoid();model.nodes[1].rotation=AxisAngle({0,0,1},.2f);
    model.nodes[2].rotation=AxisAngle({1,0,0},-.3f);
    Scene scene(std::move(model));RigBridge rig(scene,{{"humanoidMotion",true}});
    scene.nodes[1].rotation=scene.nodes[1].rotation*AxisAngle({0,1,0},.6f);
    scene.nodes[2].rotation=scene.nodes[2].rotation*AxisAngle({1,0,0},.4f);
    scene.nodes[3].rotation=AxisAngle({0,0,1},.3f);
    scene.nodes[7].rotation=AxisAngle({0,1,0},.7f);
    scene.nodes[9].position.z=.04f;
    const auto before=scene.WorldMatrices();const auto pose=rig.ReadPose();rig.ApplyPose(pose);
    const auto after=scene.WorldMatrices();
    for(size_t n=0;n<before.size();++n)for(size_t k=0;k<16;++k)NEAR(before[n].v[k],after[n].v[k]);
}
RUNTIME_TEST(Humanoid_motion_center_rotation_uses_the_hips_pivot)
{
    Scene scene(Humanoid());RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    pose.boneKeys[size_t(rig.Description().boneAliases.at(L"センター"))].rotation=AxisAngle({1,0,0},1.57079632679f);
    rig.ApplyPose(pose);NearVector(TransformPoint(scene.WorldMatrices()[1],{}),{0,1,0});
}
RUNTIME_TEST(Humanoid_motion_keeps_virtual_arm_and_hand_twist_controls)
{
    Scene scene(Humanoid());RigBridge rig(scene,{{"humanoidMotion",true}});
    const auto& aliases=rig.Description().boneAliases;
    CHECK(aliases.contains(L"左腕捩"));CHECK(aliases.contains(L"左手捩"));
    auto pose=rig.ReadPose();pose.boneKeys[size_t(aliases.at(L"左腕捩"))].rotation=AxisAngle({1,0,0},.4f);
    pose.boneKeys[size_t(aliases.at(L"左手捩"))].rotation=AxisAngle({1,0,0},.3f);
    rig.ApplyPose(pose);
    NearVector(Rotate(RotationOf(scene.WorldMatrices()[9]),{0,1,0}),{0,.76484219f,.64421769f});
}
RUNTIME_TEST(Humanoid_motion_rejects_mirrored_or_nonuniform_skeleton_scale)
{
    for(Vec3 scale:{Vec3{-1,1,1},Vec3{2,1,1}})
    {
        auto model=Humanoid();model.nodes[0].scale=scale;Scene scene(std::move(model));bool rejected=false;
        try{RigBridge rig(scene,{{"humanoidMotion",true}});}catch(const AssetError&){rejected=true;}
        CHECK(rejected);
    }
    auto model=Humanoid();model.nodes[0].scale={2,2,2};Scene scene(std::move(model));
    RigBridge rig(scene,{{"humanoidMotion",true}});const auto before=scene.WorldMatrices();rig.ApplyPose(rig.ReadPose());
    const auto after=scene.WorldMatrices();
    for(size_t n=0;n<before.size();++n)for(size_t k=0;k<16;++k)NEAR(before[n].v[k],after[n].v[k]);
}
RUNTIME_TEST(Humanoid_motion_round_trips_matrix_authored_uniform_scale)
{
    auto model=Humanoid();model.nodes[0].matrixAuthored=true;
    model.nodes[0].matrix=TRS({}, {}, {2,2,2});
    Scene scene(std::move(model));RigBridge rig(scene,{{"humanoidMotion",true}});
    const auto before=scene.WorldMatrices();rig.ApplyPose(rig.ReadPose());
    const auto after=scene.WorldMatrices();
    for(size_t n=0;n<before.size();++n)for(size_t k=0;k<16;++k)NEAR(before[n].v[k],after[n].v[k]);
}
RUNTIME_TEST(Humanoid_motion_rejects_invalid_authored_matrix_before_mutating_the_scene)
{
    for(bool mirror:{true,false})
    {
        Scene scene(Humanoid());RigBridge rig(scene,{{"humanoidMotion",true}});const auto pose=rig.ReadPose();
        scene.nodes[0].matrixAuthored=true;scene.nodes[0].matrix=mirror?TRS({}, {}, {-1,1,1}):Mat4{};
        if(!mirror)scene.nodes[0].matrix.v[4]=.3f;
        const auto before=scene.nodes[0].matrix;bool rejected=false;
        try{rig.ApplyPose(pose);}catch(const AssetError&){rejected=true;}
        CHECK(rejected);CHECK(scene.nodes[0].matrixAuthored);
        for(size_t k=0;k<16;++k)NEAR(before.v[k],scene.nodes[0].matrix.v[k]);
    }
}
