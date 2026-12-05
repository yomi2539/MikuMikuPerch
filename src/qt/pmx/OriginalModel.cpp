// SPDX-License-Identifier: GPL-3.0-only
#include "OriginalModel.hpp"
#include "Paths.hpp"
#include <Saba/Model/MMD/PMXModel.h>
#include <Saba/Model/MMD/MMDPhysics.h>
#include <Saba/Model/MMD/PMXFile.h>
#include <QString>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <btBulletDynamicsCommon.h>
#include <unordered_map>

namespace mmp::qtapp {
namespace {
using namespace saba;
using fsPath = std::filesystem::path;
Vec3 vec(glm::vec3 v) { return {v.x,v.y,v.z}; }
Vec4 vec(glm::vec4 v) { return {v.x,v.y,v.z,v.w}; }
Vec3 fromMmd(glm::vec3 v) { return {-v.x/12.5f,v.y/12.5f,-v.z/12.5f}; }
Vec3 fromSolver(glm::vec3 v) { return {-v.x/12.5f,v.y/12.5f,v.z/12.5f}; }
std::wstring wide(const std::string &s) { return QString::fromStdString(s).toStdWString(); }
void index(int id, size_t count, const char* kind, bool optional=false) {
    if ((id<0 || size_t(id)>=count) && !(optional && id==-1)) throw AssetError(std::string("PMX index out of bounds: ")+kind);
}
void validate(PMXFile &f) {
    const size_t nb=f.m_bones.size(),nv=f.m_vertices.size(),nt=f.m_textures.size();
    if (!nv || !nb || f.m_faces.empty() || f.m_materials.empty()) throw AssetError("PMX has no character geometry");
    for(auto &face:f.m_faces) for(auto id:face.m_vertices) index(int(id),nv,"face vertex");
    size_t triangles=0;
    for(auto &m:f.m_materials) {
        if(m.m_numFaceVertices<0 || m.m_numFaceVertices%3) throw AssetError("Invalid PMX material range");
        triangles+=size_t(m.m_numFaceVertices)/3;
        index(m.m_textureIndex,nt,"texture",true);index(m.m_sphereTextureIndex,nt,"sphere",true);
        index(m.m_toonTextureIndex,m.m_toonMode==PMXToonMode::Common?10:nt,"toon",true);
    }
    if(triangles!=f.m_faces.size()) throw AssetError("PMX materials do not cover its mesh");
    std::vector<unsigned char> marks(nb);
    for(size_t i=0;i<nb;++i) {
        const auto &b=f.m_bones[i];index(b.m_parentBoneIndex,nb,"bone parent",true);
        if(uint16_t(b.m_boneFlag)&0x300)index(b.m_appendBoneIndex,nb,"append bone");
        if(uint16_t(b.m_boneFlag)&0x20) {
            index(b.m_ikTargetBoneIndex,nb,"IK target");
            for(const auto& link:b.m_ikLinks)index(link.m_ikBoneIndex,nb,"IK link");
        }
        int n=int(i);
        while(n!=-1 && marks.at(size_t(n))==0) {
            marks[size_t(n)]=1;n=f.m_bones[size_t(n)].m_parentBoneIndex;index(n,nb,"parent",true);
        }
        if(n>=0 && marks[size_t(n)]==1)throw AssetError("PMX contains a cyclic skeleton");
        for(n=int(i);n!=-1 && marks[size_t(n)]==1;n=f.m_bones[size_t(n)].m_parentBoneIndex)marks[size_t(n)]=2;
    }
    for(auto &v:f.m_vertices) {
        const int mode=int(v.m_weightType);
        if(mode<0 || mode>4 || !Finite(vec(v.m_position)) || !Finite(vec(v.m_normal)))throw AssetError("Invalid PMX vertex");
        const int count=mode==0?1:mode==1||mode==3?2:4;
        for(int k=0;k<count;++k) {
            const float w=count==1?1.f:count==2&&k==1?1.f-v.m_boneWeights[0]:v.m_boneWeights[k];
            if(!std::isfinite(w))throw AssetError("Invalid PMX skin weight");
            if(w==0 && v.m_boneIndices[k]<0)v.m_boneIndices[k]=0;
            index(v.m_boneIndices[k],nb,"skin bone");
        }
    }
    for(const auto &m:f.m_morphs) {
        for(const auto &p:m.m_positionMorph)index(p.m_vertexIndex,nv,"vertex morph");
        for(const auto &p:m.m_uvMorph)index(p.m_vertexIndex,nv,"UV morph");
        for(const auto &p:m.m_boneMorph)index(p.m_boneIndex,nb,"bone morph");
        for(const auto &p:m.m_groupMorph)index(p.m_morphIndex,f.m_morphs.size(),"group morph");
        for(const auto &p:m.m_materialMorph)index(p.m_materialIndex,f.m_materials.size(),"material morph",true);
    }
    for(const auto &b:f.m_rigidbodies)index(b.m_boneIndex,nb,"physics bone",true);
    for(const auto &j:f.m_joints) {
        index(j.m_rigidbodyAIndex,f.m_rigidbodies.size(),"joint A",true);
        index(j.m_rigidbodyBIndex,f.m_rigidbodies.size(),"joint B",true);
    }
}
class PmxBackend final : public OriginalModelBackend {
public:
    std::string name;
    PMXModel solver;
    std::vector<std::vector<unsigned>> sourceVertices;

    struct FilterBone {
        glm::quat rotation{1,0,0,0};
        glm::vec3 translation{},speed{};
    };
    std::vector<unsigned> order;
    std::vector<bool> simulated;
    std::vector<FilterBone> filtered;
    std::vector<glm::mat4> rawWorld;
    // Animation pose from before the solver ran, used to restart physics from
    // the skeleton rather than from its previous (possibly tangled) result.
    std::vector<glm::mat4> animatedWorld;
    int filter=3;
    bool primed=false, moving=false;
    float movement=0;

    void setGround(bool enabled,float height) override { solver.GetMMDPhysics()->SetGround(enabled,height); }
    void setFilter(int level) override { if(level!=filter)primed=false;filter=level; }
    void setRootMotion(Vec3 v,Vec3 a) override {
        moving=Length(v)>.1f;
        solver.GetMMDPhysics()->GetDynamicsWorld()->setGravity(btVector3(-std::clamp(a.x,-294.f,294.f),
            -98.f-std::clamp(a.y,-294.f,294.f),std::clamp(a.z,-294.f,294.f)));
    }
    // Smooth a simulated bone relative to its raw parent. Render the descendants
    // under the smoothed parent, then restore Bullet's untouched simulation state.
    bool filterPose(float dt) {
        if(!filter || order.empty()){primed=false;return false;}
        auto *nodes=solver.GetNodeManager();
        const float alphaDt=std::max(.0001f,dt);
        const auto alpha=[&](float hz){return 1.f-std::exp(-6.2831853f*hz*alphaDt);};
        movement=std::clamp(movement+dt*(moving?3.f:-2.f),0.f,1.f);
        constexpr float cutoff[]{0,6,3,1.5f};
        const float still=cutoff[filter]*(1+2*movement*movement*(3-2*movement));
        for(size_t i=0;i<rawWorld.size();++i)rawWorld[i]=nodes->GetMMDNode(i)->GetGlobalTransform();
        for(auto i:order){
            auto *node=nodes->GetMMDNode(i);
            const int parent=skeleton.bones[i].parent;
            auto local=parent<0?rawWorld[i]:glm::inverse(rawWorld[parent])*rawWorld[i];
            if(simulated[i]){
                auto &f=filtered[i];auto r=glm::normalize(glm::quat_cast(local));
                glm::vec3 t(local[3]);
                if(glm::dot(f.rotation,r)<0)r=-r;
                const auto delta=glm::inverse(f.rotation)*r;
                const float angle=2*std::acos(std::clamp(delta.w,-1.f,1.f));
                if(!primed || angle>1){f.rotation=r;f.translation=t;f.speed={};}
                else {
                    const glm::vec3 axis(delta.x,delta.y,delta.z);
                    const auto turn=glm::dot(axis,axis)>1e-12f?glm::normalize(axis)*(angle/alphaDt):glm::vec3(0);
                    f.speed=glm::mix(f.speed,turn,alpha(1.f));
                    const float a=alpha(still+1.5f*glm::length(f.speed));
                    f.rotation=glm::slerp(f.rotation,r,a);f.translation=glm::mix(f.translation,t,a);
                }
                local=glm::mat4_cast(f.rotation);local[3]=glm::vec4(f.translation,1);
            }
            node->SetGlobalTransform(parent<0?local:nodes->GetMMDNode(parent)->GetGlobalTransform()*local);
        }
        primed=true;return true;
    }
    void setPhysicsQuality(int fps,int iterations) override {
        auto *physics=solver.GetMMDPhysics();physics->SetFPS(float(fps));
        physics->GetDynamicsWorld()->getSolverInfo().m_numIterations=iterations;
    }
    void resetPhysics() override {
        primed=false;
        if(!animatedWorld.empty())
            for(size_t i=0;i<animatedWorld.size();++i)
                solver.GetNodeManager()->GetMMDNode(i)->SetGlobalTransform(animatedWorld[i]);
        solver.ResetPhysics();
    }
    void evaluate(Scene &scene,const RigPose &pose,double seconds,bool physics) override {
        auto* nodes=solver.GetNodeManager();
        solver.BeginAnimation();
        auto *iks=solver.GetIKManager();
        for(size_t i=0;i<iks->GetIKSolverCount();++i) {
            auto *ik=iks->GetMMDIKSolver(i);
            ik->Enable(pose.boneKeys.at(ik->GetIKNode()->GetIndex()).ikEnabled);
        }
        for(size_t i=0;i<nodes->GetNodeCount();++i) {
            auto *n=nodes->GetMMDNode(i);const auto &k=pose.boneKeys.at(i);
            n->SetAnimationTranslate({k.position.x,k.position.y,-k.position.z});
            n->SetAnimationRotate({k.rotation.w,-k.rotation.x,-k.rotation.y,k.rotation.z});
        }
        auto *morphs=solver.GetMorphManager();
        for(size_t i=0;i<morphs->GetMorphCount();++i)morphs->GetMorph(i)->SetWeight(pose.morphKeys.at(i).value);
        solver.UpdateMorphAnimation();solver.UpdateNodeAnimation(false);
        animatedWorld.resize(nodes->GetNodeCount());
        for(size_t i=0;i<animatedWorld.size();++i)animatedWorld[i]=nodes->GetMMDNode(i)->GetGlobalTransform();
        if(physics && seconds>0)solver.UpdatePhysicsAnimation(float(seconds));
        solver.UpdateNodeAnimation(true);solver.EndAnimation();
        const bool applied=physics && filterPose(float(seconds));
        solver.Update();
        // Convert the final, physics-corrected world transforms back to local
        // transforms so perch anchors and rendered geometry share one pose.
        for(size_t i=0;i<nodes->GetNodeCount();++i) {
            const auto *n=nodes->GetMMDNode(i);auto mat=n->GetGlobalTransform();
            if(auto *parent=n->GetParent())mat=glm::inverse(parent->GetGlobalTransform())*mat;
            auto q=glm::quat_cast(mat);
            auto &local=scene.nodes[i];local.position=fromSolver(glm::vec3(mat[3]));local.rotation={q.x,-q.y,-q.z,q.w};
        }
        if(scene.posedMeshes.empty())
            for(const auto &p:scene.model->primitives)scene.posedMeshes.push_back(p.vertices);
        for(size_t i=0;i<sourceVertices.size();++i) {
            const auto &ids=sourceVertices[i];auto &out=scene.posedMeshes[i];
            for(size_t k=0;k<ids.size();++k) {
                const auto j=ids[k];out[k].position=fromSolver(solver.GetUpdatePositions()[j]);
                auto n=solver.GetUpdateNormals()[j];out[k].normal={-n.x,n.y,n.z};
                auto uv=solver.GetUpdateUVs()[j];out[k].uv[0]={uv.x,1-uv.y};
            }
            auto &m=scene.materials[i];auto &src=solver.GetMaterials()[i];
            m.colors["diffuse"]={src.m_diffuse.x,src.m_diffuse.y,src.m_diffuse.z,src.m_alpha};
            m.colors["ambient"]=vec(glm::vec4(src.m_ambient,1));m.colors["specular"]=vec(glm::vec4(src.m_specular,src.m_specularPower));
            m.colors["edge"]=vec(src.m_edgeColor);m.floats["edgeWidth"]=src.m_edgeFlag?src.m_edgeSize:0;
            m.colors["textureMul"]=vec(src.m_textureMulFactor);m.colors["textureAdd"]=vec(src.m_textureAddFactor);
            m.colors["sphereMul"]=vec(src.m_spTextureMulFactor);m.colors["sphereAdd"]=vec(src.m_spTextureAddFactor);
            m.colors["toonMul"]=vec(src.m_toonTextureMulFactor);m.colors["toonAdd"]=vec(src.m_toonTextureAddFactor);
        }
        if(applied)for(auto i:order)nodes->GetMMDNode(i)->SetGlobalTransform(rawWorld[i]);
    }

    Model load(const fsPath &file) {
        PMXFile raw{};
        if(!ReadPMXFile(&raw,PathUtf8(file).c_str()))throw AssetError("无法读取 PMX 模型");
        name = raw.m_info.m_modelName.empty() ? raw.m_info.m_englishModelName : raw.m_info.m_modelName;
        validate(raw);
        solver.SetParallelUpdateHint(1);
        QSettings settings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"), QSettings::IniFormat);
        const auto configured = settings.value("Mascot/ToonFolder", settings.value("Mascot/ToonDir")).toString().trimmed();
        const auto toon = configured.isEmpty() ? file.parent_path() : fsPath(QFileInfo(configured).absoluteFilePath().toStdU16String());
        if(!solver.Load(raw,PathUtf8(file),PathUtf8(toon)))throw AssetError("无法实例化 PMX 模型");
        solver.InitializeAnimation();
        Model model;model.source=file;
        for(const auto &b:raw.m_bones) {
            int id=int(model.nodes.size());
            Node n;n.name=b.m_name;n.parent=b.m_parentBoneIndex;
            auto local=b.m_position;if(n.parent>=0)local-=raw.m_bones.at(n.parent).m_position;
            n.position=fromMmd(local);n.path=std::to_string(id);model.nodes.push_back(n);
            RigBone bone;bone.position=vec(b.m_position);bone.parent=n.parent;
            bone.localFrame=(uint16_t(b.m_boneFlag)&0x800)!=0;bone.fixedAxis=(uint16_t(b.m_boneFlag)&0x400)!=0;
            if(bone.localFrame){bone.localAxisX=vec(b.m_localXAxis);bone.localAxisZ=vec(b.m_localZAxis);}
            if(bone.fixedAxis)bone.fixAxis=vec(b.m_fixedAxis);
            if(uint16_t(b.m_boneFlag)&0x20)bone.IKTarget=b.m_ikTargetBoneIndex;
            skeleton.bones.push_back(bone);skeleton.boneAliases.try_emplace(wide(b.m_name),id);
        }
        simulated.assign(raw.m_bones.size(),false);
        for(const auto &rb:raw.m_rigidbodies)
            if(rb.m_boneIndex>=0 && int(rb.m_op)!=0)simulated[size_t(rb.m_boneIndex)]=true;
        std::vector<std::vector<unsigned>> children(raw.m_bones.size());
        std::vector<unsigned> roots;
        for(unsigned i=0;i<raw.m_bones.size();++i){
            const auto parent=raw.m_bones[i].m_parentBoneIndex;
            if(parent<0)roots.push_back(i);else children[parent].push_back(i);
        }
        auto affected=simulated;
        for(size_t k=0;k<roots.size();++k){
            auto n=roots[k];if(affected[n])order.push_back(n);
            for(auto child:children[n]){affected[child]=affected[child]||affected[n];roots.push_back(child);}
        }
        filtered.resize(raw.m_bones.size());rawWorld.resize(raw.m_bones.size());
        for(auto [semantic,name]:std::initializer_list<std::pair<const char*,const wchar_t*>>{
            {"root",L"センター"},{"hip",L"下半身"},{"spine",L"上半身"},{"spine2",L"上半身2"},{"neck",L"首"},{"head",L"頭"},
            {"leftHand",L"左手首"},{"rightHand",L"右手首"},{"leftUpperArm",L"左腕"},{"rightUpperArm",L"右腕"},
            {"leftThigh",L"左足"},{"rightThigh",L"右足"},{"leftFoot",L"左足首"},{"rightFoot",L"右足首"},
            {"leftCalf",L"左ひざ"},{"rightCalf",L"右ひざ"},{"leftForeArm",L"左ひじ"},{"rightForeArm",L"右ひじ"}})
            if(auto it=skeleton.boneAliases.find(name);it!=skeleton.boneAliases.end())skeleton.semanticBones[semantic]=it->second;
        if(!skeleton.semanticBones.contains("head")||!skeleton.semanticBones.contains("spine"))
            throw AssetError("桌宠需要包含上半身和頭骨骼的人形 PMX 模型。");
        for(const auto &v:raw.m_vertices) {
            RigVertex r;r.position=vec(v.m_position);
            int n=v.m_weightType==PMXVertexWeight::BDEF1?1:v.m_weightType==PMXVertexWeight::BDEF2||v.m_weightType==PMXVertexWeight::SDEF?2:4;
            for(int k=0;k<n;++k){r.bone[k]=v.m_boneIndices[k];r.weight[k]=n==1?1:n==2&&k==1?1-v.m_boneWeights[0]:v.m_boneWeights[k];}
            skeleton.vertices.push_back(r);
        }
        for(const auto &m:raw.m_morphs) {
            RigMorph morph;
            for(const auto &p:m.m_positionMorph)morph.vertexOffsets.push_back({p.m_vertexIndex,vec(p.m_position)});
            for(const auto &g:m.m_groupMorph)morph.groupOffsets.push_back({g.m_morphIndex,g.m_weight});
            skeleton.morphAliases.try_emplace(wide(m.m_name),int(skeleton.morphs.size()));skeleton.morphs.push_back(std::move(morph));
        }
        size_t face=0;
        std::map<fsPath,int> textures;
        for(size_t i=0;i<raw.m_materials.size();++i) {
            const auto &m=raw.m_materials[i];const auto &sm=solver.GetMaterials()[i];
            Material mat;mat.name=m.m_name;mat.shader="MMD/PMX";mat.doubleSided=sm.m_bothFace;
            mat.ints["castShadow"]=sm.m_shadowCaster;mat.ints["receiveShadow"]=sm.m_shadowReceiver;
            mat.ints["sharedToon"] = m.m_toonMode == PMXToonMode::Common && m.m_toonTextureIndex >= 0;
            mat.ints["sphereMode"]=int(sm.m_spTextureMode);
            auto bind=[&](const char* slot,const std::string& name) {
                if(name.empty())return;
                auto path=PathFromUtf8(name);
                if(!std::filesystem::is_regular_file(path)) {
                    // PMX models authored on Windows often differ in texture filename case.
                    const QFileInfo info(QString::fromStdU16String(path.u16string()));
                    const auto siblings=info.dir().entryList(QDir::Files);
                    const auto it=std::find_if(siblings.begin(),siblings.end(),[&](const QString& item){
                        return item.compare(info.fileName(),Qt::CaseInsensitive)==0;
                    });
                    if(it==siblings.end())return;
                    path=fsPath(info.dir().absoluteFilePath(*it).toStdU16String());
                }
                auto [it,added]=textures.emplace(path,int(model.textures.size()));
                if(added){Texture tex;tex.path=path;model.textures.push_back(std::move(tex));}
                mat.textures[slot].texture=it->second;
            };
            bind("base",sm.m_texture);bind("sphere",sm.m_spTexture);bind("toon",sm.m_toonTexture);
            model.materials.push_back(std::move(mat));Primitive p;p.material=int(i);
            std::unordered_map<unsigned,unsigned> mapped;
            auto &ids=sourceVertices.emplace_back();
            for(int t=0;t<m.m_numFaceVertices/3;++t,++face)for(auto idx:raw.m_faces[face].m_vertices) {
                auto [it,added]=mapped.try_emplace(idx,unsigned(ids.size()));
                if(added){ids.push_back(idx);Vertex v;v.position=fromMmd(raw.m_vertices[idx].m_position);v.color.w=raw.m_vertices[idx].m_edgeMag;p.vertices.push_back(v);}
                p.indices.push_back(it->second);
            }
            model.primitives.push_back(std::move(p));
        }
        return model;
    }
};
}
std::unique_ptr<Character> openOriginalModel(const fsPath &file) {
    auto backend=std::make_shared<PmxBackend>();auto model=backend->load(file);
    const auto name = backend->name;
    return Character::FromOriginal(file,std::move(model),std::move(backend),{{"name",name}});
}
}
