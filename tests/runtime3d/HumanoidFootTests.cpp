// SPDX-License-Identifier: GPL-3.0-only
#include "Test.hpp"
#include <mmp/runtime3d/RigBridge.hpp>
using namespace mmp;
namespace {
Model Feet(bool rotatedAxes=false)
{
    Model model;
    auto add=[&](const char* name,int parent,Vec3 position){
        Node node;node.name=node.path=name;node.parent=parent;node.position=position;model.nodes.push_back(node);
    };
    add("Root",-1,{});add("Hip",0,{0,1.1f,0});add("Spine",1,{0,.2f,0});
    add("Neck",2,{0,.2f,0});add("Head",3,{0,.1f,0});
    add("L_Thigh",1,{.1f,0,0});add("L_Calf",5,{0,-.5f,0});add("L_Foot",6,{0,-.5f,0});
    add("L_Toe",7,{0,-.1f,-.2f});
    add("R_Thigh",1,{-.1f,0,0});add("R_Calf",9,{0,-.5f,0});add("R_Foot",10,{0,-.5f,0});
    add("R_Toe",11,{0,-.1f,-.2f});
    if(rotatedAxes)
    {
        model.nodes[0].rotation=AxisAngle({0,1,0},.7f);
        for(int foot:{7,11})
        {
            const auto q=AxisAngle({0,1,0},.4f);model.nodes[size_t(foot)].rotation=q;
            model.nodes[size_t(foot+1)].position=Rotate(Conjugate(q),{0,-.1f,-.2f});
        }
    }
    return model;
}
Vec3 Position(const Scene& scene,const RigBridge& rig,int node)
{
    return rig.NativeToHost(TransformPoint(scene.WorldMatrices()[size_t(node)],{}));
}
void Direction(const Scene& scene,const RigBridge& rig,Vec3 expected)
{
    const auto actual=Normalize(Position(scene,rig,rig.Bone("leftToe"))-Position(scene,rig,rig.Bone("leftFoot")));
    CHECK(Dot(actual,Normalize(expected))>.9999f);
}
}
RUNTIME_TEST(Humanoid_feet_keep_MMD_foot_parent_and_toe_IK_controls)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});const auto& aliases=rig.Description().boneAliases;
    CHECK(aliases.contains(L"左足IK親"));CHECK(aliases.contains(L"右足IK親"));
    CHECK(aliases.contains(L"左つま先ＩＫ"));CHECK(aliases.contains(L"右つま先ＩＫ"));
    CHECK(rig.Description().bones[size_t(aliases.at(L"左つま先ＩＫ"))].parent==aliases.at(L"左足ＩＫ"));
}
RUNTIME_TEST(Humanoid_toe_IK_aims_the_ankle_with_native_rest_axes)
{
    for(bool rotated:{false,true})
    {
        Scene scene(Feet(rotated));RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
        const auto& aliases=rig.Description().boneAliases;
        CHECK(aliases.contains(L"左つま先ＩＫ"));
        pose.boneKeys[size_t(aliases.at(L"左足ＩＫ"))].rotation=AxisAngle({0,1,0},.6f);
        pose.boneKeys[size_t(aliases.at(L"左つま先ＩＫ"))].position={1,.4f,0};
        rig.ApplyPose(pose);
        Direction(scene,rig,{std::cos(.6f)-2.5f*std::sin(.6f),-.85f,-std::sin(.6f)-2.5f*std::cos(.6f)});
        NEAR(Length(Position(scene,rig,rig.Bone("leftToe"))-Position(scene,rig,rig.Bone("leftFoot"))),std::sqrt(1.25f*1.25f+2.5f*2.5f));
    }
}
RUNTIME_TEST(Humanoid_toe_IK_disabled_preserves_FK_ankle_rotation)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    const auto& aliases=rig.Description().boneAliases;CHECK(aliases.contains(L"左つま先ＩＫ"));
    pose.boneKeys[size_t(rig.Bone("leftFoot"))].rotation=AxisAngle({0,0,1},.2f);
    pose.boneKeys[size_t(aliases.at(L"左足ＩＫ"))].rotation=AxisAngle({0,1,0},1);
    pose.boneKeys[size_t(aliases.at(L"左つま先ＩＫ"))].ikEnabled=false;
    rig.ApplyPose(pose);
    Direction(scene,rig,{1.25f*std::sin(.2f),-1.25f*std::cos(.2f),-2.5f});
}
RUNTIME_TEST(Humanoid_foot_IK_parent_transform_moves_the_ankle_target)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    const auto& aliases=rig.Description().boneAliases;CHECK(aliases.contains(L"左足IK親"));
    auto& parent=pose.boneKeys[size_t(aliases.at(L"左足IK親"))];parent.position={1,.5f,0};parent.rotation=AxisAngle({0,0,1},.2f);
    pose.boneKeys[size_t(aliases.at(L"左足ＩＫ"))].position={0,.2f,0};
    rig.ApplyPose(pose);const auto p=Position(scene,rig,rig.Bone("leftFoot"));
    // The native MMD iterative solver can leave a sub-millimetre positional
    // residual while respecting the knee hinge and keeping bone lengths fixed.
    const Vec3 expected{2.25f-1.35f*std::sin(.2f),.6f+1.35f*std::cos(.2f),0};
    CHECK(Length(p-expected)<.0125f);
}
RUNTIME_TEST(Humanoid_feet_round_trip_under_moving_scene_root)
{
    Scene scene(Feet(true));RigBridge rig(scene,{{"humanoidMotion",true}});
    scene.nodes[0].position={.3f,0,.2f};scene.nodes[0].rotation=AxisAngle({0,1,0},1);
    scene.nodes[5].rotation=AxisAngle({1,0,0},.3f);
    scene.nodes[6].rotation=AxisAngle({1,0,0},-.5f);
    const auto before=scene.WorldMatrices();rig.ApplyPose(rig.ReadPose());const auto after=scene.WorldMatrices();
    for(size_t i=0;i<before.size();++i)for(size_t j=0;j<16;++j)NEAR(before[i].v[j],after[i].v[j]);
}
RUNTIME_TEST(Humanoid_toe_IK_can_remain_active_while_leg_IK_is_disabled)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    const auto& aliases=rig.Description().boneAliases;CHECK(aliases.contains(L"左つま先ＩＫ"));
    pose.boneKeys[size_t(aliases.at(L"左足ＩＫ"))].ikEnabled=false;
    pose.boneKeys[size_t(rig.Bone("leftThigh"))].rotation=AxisAngle({1,0,0},.25f);
    rig.ApplyPose(pose);const auto foot=Position(scene,rig,rig.Bone("leftFoot"));
    NEAR(foot.x,1.25f);NEAR(foot.y,13.75f-12.5f*std::cos(.25f));NEAR(foot.z,-12.5f*std::sin(.25f));
    Direction(scene,rig,{0,-foot.y,-2.5f-foot.z});
}
RUNTIME_TEST(Humanoid_foot_IK_twist_does_not_spin_the_sole_with_an_unchanged_toe_target)
{
    for(bool rotated:{false,true})
    {
        Scene scene(Feet(rotated));RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
        const auto target=rig.Description().boneAliases.at(L"左足ＩＫ");
        // Rotating the control about its ankle-to-toe axis leaves the toe target
        // point unchanged. MMD's toe solve therefore keeps the FK sole upright.
        pose.boneKeys[size_t(target)].rotation=AxisAngle(Normalize(Vec3{0,-1,-2}),1);
        rig.ApplyPose(pose);
        const auto up=Normalize(TransformVector(scene.WorldMatrices()[size_t(rig.Bone("leftFoot"))],{0,1,0}));
        NEAR(up.x,0);NEAR(up.y,1);NEAR(up.z,0);
    }
}
RUNTIME_TEST(Humanoid_leg_IK_keeps_the_MMD_knee_hinge_when_the_thigh_is_twisted)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    pose.boneKeys[size_t(rig.Bone("leftThigh"))].rotation=AxisAngle({0,1,0},1.2f);
    const auto control=rig.Description().boneAliases.at(L"左足ＩＫ");
    pose.boneKeys[size_t(control)].position={2,1,-1};
    pose.boneKeys[size_t(control)].rotation=AxisAngle({0,1,0},1.2f);
    rig.ApplyPose(pose);const auto knee=rig.ReadPose().boneKeys[size_t(rig.Bone("leftCalf"))].rotation;
    NEAR(knee.y,0);NEAR(knee.z,0);CHECK(std::abs(knee.x)>.01f);
}
RUNTIME_TEST(Humanoid_leg_IK_constrains_an_authored_knee_twist_at_a_satisfied_goal)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    pose.boneKeys[size_t(rig.Bone("leftCalf"))].rotation=AxisAngle({0,1,0},.5f);
    rig.ApplyPose(pose);const auto knee=rig.ReadPose().boneKeys[size_t(rig.Bone("leftCalf"))].rotation;
    NEAR(knee.y,0);NEAR(knee.z,0);
}
RUNTIME_TEST(Humanoid_native_FK_knee_twists_round_trip_without_a_host_override)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});
    scene.nodes[6].rotation=AxisAngle({0,1,0},.5f);
    const auto before=scene.WorldMatrices();rig.ApplyPose(rig.ReadPose());const auto after=scene.WorldMatrices();
    for(size_t i=0;i<before.size();++i)for(size_t j=0;j<16;++j)NEAR(before[i].v[j],after[i].v[j]);
}
RUNTIME_TEST(Humanoid_leg_IK_does_not_accumulate_small_authored_knee_twists)
{
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true}});
    const auto calf=size_t(rig.Bone("leftCalf"));
    for(int frame=0;frame<300;++frame)
    {
        auto pose=rig.ReadPose();
        pose.boneKeys[calf].rotation=Normalize(AxisAngle({0,1,0},.002f)*pose.boneKeys[calf].rotation);
        rig.ApplyPose(pose);
    }
    const auto knee=rig.ReadPose().boneKeys[calf].rotation;
    NEAR(knee.y,0);NEAR(knee.z,0);
    for(const auto& node:scene.nodes)CHECK(node.scale.x==1&&node.scale.y==1&&node.scale.z==1);
}
RUNTIME_TEST(Humanoid_toe_IK_solves_an_exactly_opposite_target_without_nonfinite_rotation)
{
    auto model=Feet();model.nodes[1].position.y=1.125f;
    model.nodes[8].position={0,-.125f,-.25f};
    Scene scene(std::move(model));RigBridge rig(scene,{{"humanoidMotion",true}});auto pose=rig.ReadPose();
    const auto control=rig.Description().boneAliases.at(L"左つま先ＩＫ");
    pose.boneKeys[size_t(control)].position={0,3.125f,6.25f};rig.ApplyPose(pose);
    Direction(scene,rig,{0,1.5625f,3.125f});
    for(const auto& matrix:scene.WorldMatrices())for(float value:matrix.v)CHECK(std::isfinite(value));
}
RUNTIME_TEST(Humanoid_toe_IK_reference_preserves_motion_direction_and_native_toe_length)
{
    for(bool rotated:{false,true})
    {
        Scene source(Feet());RigBridge reference(source,{{"humanoidMotion",true}});
        auto model=Feet(rotated);
        model.nodes[8].position=Rotate(Conjugate(model.nodes[7].rotation),{0,-.05f,-.1f});
        Scene native(std::move(model));
        RigBridge rig(native,{{"humanoidMotion",true},{"mmdFootReference",{
            {"left",{{"toe",{0,-1.25f,-2.5f}},{"toeIK",{0,-1.25f,-2.5f}}}}
        }}});
        const auto rest=native.WorldMatrices();const int foot=rig.Bone("leftFoot"),toe=rig.Bone("leftToe");
        const Vec3 restToe=rig.NativeToHost(TransformPoint(rest[size_t(toe)],{})-TransformPoint(rest[size_t(foot)],{}));
        auto pose=rig.ReadPose(),sourcePose=reference.ReadPose();
        for(auto* entry:{&pose,&sourcePose})
        {
            const auto& desc=entry==&pose?rig.Description():reference.Description();
            entry->boneKeys[size_t(desc.boneAliases.at(L"左足ＩＫ"))].rotation=AxisAngle({0,1,0},.6f);
            entry->boneKeys[size_t(desc.boneAliases.at(L"左つま先ＩＫ"))].position={1,.4f,0};
        }
        reference.ApplyPose(sourcePose);rig.ApplyPose(pose);
        const auto nativeWorld=native.WorldMatrices();const auto frame=RotationOf(rig.HostTransform());
        const auto delta=Normalize(frame*RotationOf(nativeWorld[size_t(foot)])*Conjugate(RotationOf(rest[size_t(foot)]))*Conjugate(frame));
        const auto expected=RotationOf(source.WorldMatrices()[size_t(reference.Bone("leftFoot"))]);
        CHECK(std::abs(delta.x*expected.x+delta.y*expected.y+delta.z*expected.z+delta.w*expected.w)>1-1e-6f);
        const auto actual=rig.NativeToHost(TransformPoint(nativeWorld[size_t(toe)],{})-TransformPoint(nativeWorld[size_t(foot)],{}));
        const auto expectedToe=Rotate(expected,restToe);
        NEAR(actual.x,expectedToe.x);NEAR(actual.y,expectedToe.y);NEAR(actual.z,expectedToe.z);
        NEAR(Length(actual),Length(restToe));
    }
}
RUNTIME_TEST(Humanoid_toe_IK_reference_round_trips_native_FK_with_different_control_offsets)
{
    Scene scene(Feet(true));RigBridge rig(scene,{{"humanoidMotion",true},{"mmdFootReference",{
        {"left",{{"toe",{0,-1.25f,-2.5f}},{"toeIK",{0,-1.35f,-2.6f}}}}
    }}});
    scene.nodes[0].position={.3f,0,.2f};scene.nodes[0].rotation=AxisAngle({0,1,0},1);
    scene.nodes[5].rotation=AxisAngle({1,0,0},.3f);scene.nodes[6].rotation=AxisAngle({0,1,0},.4f);
    scene.nodes[7].rotation=AxisAngle({0,0,1},.2f);scene.nodes[8].position.y-=.03f;
    const auto before=scene.WorldMatrices();rig.ApplyPose(rig.ReadPose());const auto after=scene.WorldMatrices();
    for(size_t i=0;i<before.size();++i)for(size_t j=0;j<16;++j)NEAR(before[i].v[j],after[i].v[j]);
}
namespace {
nlohmann::json ReferenceLeg(const RigDescription* source=nullptr)
{
    nlohmann::json result={{"root",{0,0,0}},{"center",{0,13.75f,0}},{"groove",{0,13.75f,0}},
            {"hip",{0,13.75f,0}},{"thigh",{1.25f,13.75f,0}},{"calf",{1.25f,7.5f,0}},
            {"ankle",{1.25f,1.25f,0}},{"ikParent",{1.25f,.1f,0}},{"ik",{1.25f,1.25f,0}},
            {"iterations",256},{"rotationLimit",2.f},{"kneeLimit",{-3.141592654f,-.008726646f}}};
    if(source)
    {
        const std::array<std::pair<const char*,int>,9> fields{{{"root",source->semanticBones.at("root")},{"center",source->boneAliases.at(L"センター")},{"groove",source->boneAliases.at(L"グルーブ")},{"hip",source->semanticBones.at("hip")},{"thigh",source->semanticBones.at("leftThigh")},{"calf",source->semanticBones.at("leftCalf")},{"ankle",source->semanticBones.at("leftFoot")},{"ikParent",source->semanticBones.at("leftFootIKParent")},{"ik",source->semanticBones.at("leftFootIK")}}};
        for(const auto& [name,index]:fields){const auto v=source->bones[size_t(index)].position;result[name]={v.x,v.y,v.z};}
    }
    return result;
}
}
RUNTIME_TEST(Humanoid_reference_leg_keeps_foot_motion_when_limb_proportions_differ)
{
    for(bool rotated:{false,true})
    {
        Scene source(Feet());RigBridge reference(source,{{"humanoidMotion",true}});
        auto model=Feet(rotated);model.nodes[7].position={0,-.45f,0};
        model.nodes[8].position=Rotate(Conjugate(model.nodes[7].rotation),{0,-.05f,-.1f});
        Scene native(std::move(model));RigBridge rig(native,{{"humanoidMotion",true},{"mmdFootReference",{
            {"left",{{"toe",{0,-1.25f,-2.5f}},{"leg",ReferenceLeg(&reference.Description())}}}
        }}});
        const auto rest=native.WorldMatrices();auto pose=rig.ReadPose(),sourcePose=reference.ReadPose();
        for(auto* entry:{&pose,&sourcePose})
        {
            const auto& desc=entry==&pose?rig.Description():reference.Description();
            entry->boneKeys[size_t(desc.semanticBones.at("leftThigh"))].rotation=AxisAngle({0,1,0},1.2f);
            auto& foot=entry->boneKeys[size_t(desc.boneAliases.at(L"左足ＩＫ"))];foot.position={2,1,-1};foot.rotation=AxisAngle({0,1,0},1.2f);
            entry->boneKeys[size_t(desc.boneAliases.at(L"左つま先ＩＫ"))].position={1,.4f,0};
        }
        reference.ApplyPose(sourcePose);rig.ApplyPose(pose);
        const auto world=native.WorldMatrices();const auto frame=RotationOf(rig.HostTransform());const int foot=rig.Bone("leftFoot");
        const auto actual=Normalize(frame*RotationOf(world[size_t(foot)])*Conjugate(RotationOf(rest[size_t(foot)]))*Conjugate(frame));
        const auto expected=RotationOf(source.WorldMatrices()[size_t(reference.Bone("leftFoot"))]);
        CHECK(std::abs(actual.x*expected.x+actual.y*expected.y+actual.z*expected.z+actual.w*expected.w)>1-1e-6f);
        NEAR(Length(Position(native,rig,rig.Bone("leftCalf"))-Position(native,rig,rig.Bone("leftThigh"))),6.25f);
        NEAR(Length(Position(native,rig,foot)-Position(native,rig,rig.Bone("leftCalf"))),5.625f);
        NEAR(Length(Position(native,rig,rig.Bone("leftToe"))-Position(native,rig,foot)),Length(rig.NativeToHost(TransformPoint(rest[size_t(rig.Bone("leftToe"))],{})-TransformPoint(rest[size_t(foot)],{}))));
    }
}
RUNTIME_TEST(Humanoid_reference_leg_preserves_captured_native_FK)
{
    Scene scene(Feet(true));RigBridge rig(scene,{{"humanoidMotion",true},{"mmdFootReference",{
        {"left",{{"toe",{0,-1.25f,-2.5f}},{"toeIK",{0,-1.35f,-2.6f}},{"leg",ReferenceLeg()}}}
    }}});
    scene.nodes[0].position={.3f,0,.2f};scene.nodes[0].rotation=AxisAngle({0,1,0},1);
    scene.nodes[5].rotation=AxisAngle({1,0,0},.3f);scene.nodes[6].rotation=AxisAngle({0,1,0},.4f);
    scene.nodes[7].rotation=AxisAngle({0,0,1},.2f);scene.nodes[8].position.y-=.03f;
    const auto before=scene.WorldMatrices();rig.ApplyPose(rig.ReadPose());const auto after=scene.WorldMatrices();
    for(size_t i=0;i<before.size();++i)for(size_t j=0;j<16;++j)NEAR(before[i].v[j],after[i].v[j]);
}
RUNTIME_TEST(Humanoid_reference_leg_respects_leg_and_toe_IK_switches)
{
    Scene authoring(Feet());RigBridge source(authoring,{{"humanoidMotion",true}});
    Scene with(Feet()),without(Feet());
    RigBridge rig(with,{{"humanoidMotion",true},{"mmdFootReference",{{"left",{{"toe",{0,-1.25f,-2.5f}},{"leg",ReferenceLeg(&source.Description())}}}}}});
    RigBridge base(without,{{"humanoidMotion",true},{"mmdFootReference",{{"left",{{"toe",{0,-1.25f,-2.5f}}}}}}});
    for(bool toeEnabled:{false,true})
    {
        with.Restore();without.Restore();auto p=rig.ReadPose(),q=base.ReadPose();
        for(auto* pose:{&p,&q})
        {
            const auto& d=pose==&p?rig.Description():base.Description();
            pose->boneKeys[size_t(d.semanticBones.at("leftThigh"))].rotation=AxisAngle({1,0,0},.25f);
            pose->boneKeys[size_t(d.semanticBones.at("leftFoot"))].rotation=AxisAngle({0,0,1},.2f);
            auto& foot=pose->boneKeys[size_t(d.boneAliases.at(L"左足ＩＫ"))];foot.position={2,1,-1};foot.ikEnabled=!toeEnabled;
            auto& toe=pose->boneKeys[size_t(d.boneAliases.at(L"左つま先ＩＫ"))];toe.position={1,.4f,0};toe.ikEnabled=toeEnabled;
        }
        rig.ApplyPose(p);base.ApplyPose(q);const auto a=with.WorldMatrices(),b=without.WorldMatrices();
        for(size_t i=0;i<a.size();++i)for(size_t j=0;j<16;++j)NEAR(a[i].v[j],b[i].v[j]);
    }
}
RUNTIME_TEST(Humanoid_reference_leg_is_continuous_when_an_IK_goal_starts_moving)
{
    Scene authoring(Feet());RigBridge source(authoring,{{"humanoidMotion",true}});
    Scene scene(Feet());RigBridge rig(scene,{{"humanoidMotion",true},{"mmdFootReference",{{"left",{{"toe",{0,-1.25f,-2.5f}},{"leg",ReferenceLeg(&source.Description())}}}}}});
    Quat previous{};
    for(int frame=0;frame<=30;++frame)
    {
        scene.Restore();auto p=rig.ReadPose();p.boneKeys[size_t(rig.Bone("leftFootIK"))].position={frame*.005f,0,0};rig.ApplyPose(p);
        const auto q=RotationOf(scene.WorldMatrices()[size_t(rig.Bone("leftFoot"))]);
        const float cosine=std::abs(q.x*previous.x+q.y*previous.y+q.z*previous.z+q.w*previous.w);
        CHECK(cosine>std::cos(.5f*3.141592654f/180/2));previous=q;
    }
}
