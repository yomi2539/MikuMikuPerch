// SPDX-License-Identifier: GPL-3.0-only
#include <mmp/runtime3d/RigBridge.hpp>
#include <Saba/Model/MMD/MMDNode.h>
#include <Saba/Model/MMD/MMDIkSolver.h>

namespace mmp {
namespace {
void SolveToe(saba::MMDNode& ankle,saba::MMDNode& endpoint,saba::MMDNode& goal)
{
    const auto head=glm::vec3(ankle.GetGlobalTransform()[3]);
    const auto from=glm::vec3(endpoint.GetGlobalTransform()[3])-head,to=glm::vec3(goal.GetGlobalTransform()[3])-head;
    if(glm::length(from)<1e-6f||glm::length(to)<1e-6f)return;
    const auto a=glm::normalize(from),b=glm::normalize(to);
    if(glm::dot(a,b)<0&&glm::length(glm::cross(a,b))<1e-6f)
    {
        const auto q=FromTo({from.x,from.y,-from.z},{to.x,to.y,-to.z});
        const auto& current=ankle.GetGlobalTransform();auto desired=glm::mat4_cast(glm::quat(q.w,-q.x,-q.y,q.z))*current;
        desired[3]=current[3];const auto* parent=ankle.GetParent();
        ankle.SetLocalTransform(parent?glm::inverse(parent->GetGlobalTransform())*desired:desired);ankle.UpdateGlobalTransform();
        return;
    }
    saba::MMDIkSolver solver;solver.SetIKNode(&goal);solver.SetTargetNode(&endpoint);
    solver.SetIterateCount(3);solver.SetLimitAngle(4);solver.AddIKChain(&ankle);solver.Solve();
}
Mat4 FromSaba(const glm::mat4& matrix)
{
    Mat4 result;
    for(int row=0;row<4;++row)for(int column=0;column<4;++column)
        result.At(row,column)=matrix[column][row]*(row==2?-1.f:1.f)*(column==2?-1.f:1.f);
    return result;
}
glm::mat4 ToSaba(const Mat4& matrix)
{
    glm::mat4 result(1);
    for(int row=0;row<4;++row)for(int column=0;column<4;++column)
        result[column][row]=matrix.At(row,column)*(row==2?-1.f:1.f)*(column==2?-1.f:1.f);
    return result;
}
}
bool RigBridge::SolveReferenceFoot(size_t side,const RigPose& pose,Mat4& ankleWorld,Vec3& toeAim) const
{
    const auto& reference=footReferences[side];if(!reference.enabled)return false;
    const std::string s=side==0?"left":"right";
    const std::array<int,11> keys{root,center,groove,Bone("hip"),thigh[side],calf[side],foot[side],Bone(s+"Toe"),Bone(s+"FootIKParent"),footIK[side],Bone(s+"ToeIK")};
    const std::array<int,11> parents{-1,0,1,2,3,4,5,6,0,8,9};std::array<saba::MMDNode,11> nodes;
    for(size_t i=0;i<nodes.size();++i)
    {
        const auto position=reference.positions[i]-(parents[i]<0?Vec3{}:reference.positions[size_t(parents[i])]);
        RigBoneKey key;if(keys[i]>=0)key=pose.boneKeys[size_t(keys[i])];const auto rotation=Normalize(key.rotation);
        nodes[i].SetTranslate({position.x,position.y,-position.z});nodes[i].SetAnimationTranslate({key.position.x,key.position.y,-key.position.z});
        nodes[i].SetAnimationRotate({rotation.w,-rotation.x,-rotation.y,rotation.z});
        if(parents[i]>=0)nodes[size_t(parents[i])].AddChild(&nodes[i]);
    }
    for(size_t i:{4,5,6})nodes[i].EnableIK(true);
    for(auto& node:nodes)node.UpdateLocalTransform();nodes[0].UpdateGlobalTransform();
    saba::MMDIkSolver leg;leg.SetIKNode(&nodes[9]);leg.SetTargetNode(&nodes[6]);leg.SetIterateCount(uint32_t(reference.iterations));leg.SetLimitAngle(reference.rotationLimit);
    leg.AddIKChain(&nodes[5],true,{reference.kneeLimit[0],0,0},{reference.kneeLimit[1],0,0});leg.AddIKChain(&nodes[4]);leg.Solve();
    SolveToe(nodes[6],nodes[7],nodes[10]);ankleWorld=FromSaba(nodes[6].GetGlobalTransform());
    const auto aim=glm::vec3(nodes[10].GetGlobalTransform()[3])-glm::vec3(nodes[6].GetGlobalTransform()[3]);toeAim={aim.x,aim.y,-aim.z};
    return true;
}
// Saba's native PMX solver uses right-handed coordinates. The motion proxy is
// MMD model space; reflecting Z here matches OriginalModel's animation boundary.
void RigBridge::SolveHumanoidIk(const RigPose& pose,std::vector<Mat4>& proxyWorld,const std::array<bool,2>& preserveCapturedFk) const
{
    std::vector<saba::MMDNode> nodes(description.bones.size());
    for(int node:proxyOrder)
    {
        const size_t n=size_t(node);const auto& bone=description.bones[n];const auto& key=pose.boneKeys[n];
        const Vec3 position=bone.position-(bone.parent<0?Vec3{}:description.bones[size_t(bone.parent)].position);
        const auto rotation=Normalize(key.rotation);
        nodes[n].SetTranslate({position.x,position.y,-position.z});
        nodes[n].SetAnimationTranslate({key.position.x,key.position.y,-key.position.z});
        nodes[n].SetAnimationRotate({rotation.w,-rotation.x,-rotation.y,rotation.z});
        if(bone.parent>=0)nodes[size_t(bone.parent)].AddChild(&nodes[n]);
    }
    std::array<bool,2> solvedLeg{};
    for(size_t side=0;side<2;++side)
        if(footIK[side]>=0)
        {
            nodes[size_t(thigh[side])].EnableIK(true);nodes[size_t(calf[side])].EnableIK(true);
            nodes[size_t(foot[side])].EnableIK(true);
        }
    for(int node:proxyOrder)nodes[size_t(node)].UpdateLocalTransform();
    for(int node:proxyOrder)if(description.bones[size_t(node)].parent<0)nodes[size_t(node)].UpdateGlobalTransform();
    for(size_t side=0;side<2;++side)
    {
        if(footIK[side]<0||!pose.boneKeys[size_t(footIK[side])].ikEnabled)continue;
        const auto target=glm::vec3(nodes[size_t(footIK[side])].GetGlobalTransform()[3]);
        const auto current=glm::vec3(nodes[size_t(foot[side])].GetGlobalTransform()[3]);
        // An unchanged native FK capture can contain a knee twist; an authored
        // MMD knee must obey its hinge even if the ankle is already at the goal.
        const auto knee=Normalize(pose.boneKeys[size_t(calf[side])].rotation);
        if(glm::length(target-current)<1e-4f&&
           (knee.y*knee.y+knee.z*knee.z<1e-10f||preserveCapturedFk[side]))continue;
        saba::MMDIkSolver solver;solver.SetIKNode(&nodes[size_t(footIK[side])]);solver.SetTargetNode(&nodes[size_t(foot[side])]);
        // Straight native rest poses need more CCD iterations than typical PMX
        // poses to converge after a foot-parent lift. Keep the same constraints.
        solver.SetIterateCount(256);solver.SetLimitAngle(2);
        solver.AddIKChain(&nodes[size_t(calf[side])],true);solver.AddIKChain(&nodes[size_t(thigh[side])]);solver.Solve();
        solvedLeg[side]=true;
    }
    for(size_t side=0;side<2;++side)
    {
        if(foot[side]<0)continue;
        const std::string s=side==0?"left":"right";const int control=Bone(s+"ToeIK");
        const int toe=control<0?-1:description.bones[size_t(control)].IKTarget;
        if(control>=0&&toe>=0&&pose.boneKeys[size_t(control)].ikEnabled)
        {
            Mat4 referenceWorld;Vec3 referenceAim;
            if(solvedLeg[side]&&SolveReferenceFoot(side,pose,referenceWorld,referenceAim))
            {
                // Native proportions determine the reachable ankle position;
                // the authoring skeleton determines the intended sole rotation.
                const auto& current=nodes[size_t(foot[side])].GetGlobalTransform();
                auto desired=ToSaba(referenceWorld);
                desired[3]=current[3];const int parent=description.bones[size_t(foot[side])].parent;
                nodes[size_t(foot[side])].SetLocalTransform(parent<0?desired:glm::inverse(nodes[size_t(parent)].GetGlobalTransform())*desired);
                nodes[size_t(foot[side])].UpdateGlobalTransform();
                // Transfer the reference aim relative to the actual ankle. A
                // target beyond the native leg's reach must not tip the sole.
                auto target=nodes[size_t(control)].GetGlobalTransform();target[3]=desired[3]+glm::vec4(referenceAim.x,referenceAim.y,-referenceAim.z,0);
                const auto* controlParent=nodes[size_t(control)].GetParent();
                nodes[size_t(control)].SetLocalTransform(controlParent?glm::inverse(controlParent->GetGlobalTransform())*target:target);
                nodes[size_t(control)].UpdateGlobalTransform();
                continue;
            }
            SolveToe(nodes[size_t(foot[side])],nodes[size_t(toe)],nodes[size_t(control)]);
        }
        else if(control<0&&footIK[side]>=0&&pose.boneKeys[size_t(footIK[side])].ikEnabled)
        {
            const auto& current=nodes[size_t(foot[side])].GetGlobalTransform();
            auto desired=nodes[size_t(footIK[side])].GetGlobalTransform();desired[3]=current[3];
            const int parent=description.bones[size_t(foot[side])].parent;
            nodes[size_t(foot[side])].SetLocalTransform(parent<0?desired:glm::inverse(nodes[size_t(parent)].GetGlobalTransform())*desired);
            nodes[size_t(foot[side])].UpdateGlobalTransform();
        }
    }
    for(int node:proxyOrder)
    {
        proxyWorld[size_t(node)]=FromSaba(nodes[size_t(node)].GetGlobalTransform());
    }
}
}
