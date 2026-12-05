// SPDX-License-Identifier: GPL-3.0-only
#include "Character.hpp"
#include "QtRenderer.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <numbers>
namespace mmp {
Character::~Character()=default;
std::unique_ptr<Character> Character::FromOriginal(std::filesystem::path file,Model model,std::shared_ptr<OriginalModelBackend> backend,nlohmann::json configuration){
 if(!backend||model.primitives.empty())throw AssetError("empty native PMX model");
 auto actor=std::unique_ptr<Character>(new Character);
 actor->information.providerId="mmp.pmx";actor->information.source=QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()));
 actor->information.configuration=QJsonDocument::fromJson(QByteArray::fromStdString(configuration.dump())).object();
 actor->information.name=actor->information.configuration.value("name").toString();
 actor->information.capabilities={"humanoid3d","vmd","mouth","look","physics","walk","sit","hang"};
 actor->current=std::make_shared<CharacterState>(std::make_shared<const Model>(std::move(model)),std::move(backend));
 actor->Update(0);return actor;
}
mmp::sdk::AvatarInfo Character::info()const{return information;}
void Character::Measure(CharacterState&state){
 const float max=std::numeric_limits<float>::max();state.bounds={{max,max,max},{-max,-max,-max}};bool visible=false;
 for(size_t i=0;i<state.scene.model->primitives.size();++i)if(state.scene.Visible(i))for(const auto&v:state.scene.Deform(i)){
  const auto p=state.rig.NativeToHost(v.position);if(!Finite(p))throw AssetError("non-finite character bounds");
  state.bounds.lo={std::min(state.bounds.lo.x,p.x),std::min(state.bounds.lo.y,p.y),std::min(state.bounds.lo.z,p.z)};
  state.bounds.hi={std::max(state.bounds.hi.x,p.x),std::max(state.bounds.hi.y,p.y),std::max(state.bounds.hi.z,p.z)};visible=true;
 }
 if(!visible)throw AssetError("character has no visible geometry");
}
void Character::Update(double dt,const PoseLayer&layer){
 if(!std::isfinite(dt)||dt<0)throw AssetError("invalid character delta time");if(dt>.25){ResetPhysics();dt=0;}
 auto&state=*current;if(!input_.paused)state.time+=dt;auto pose=state.rig.ReadPose();if(layer)layer(state.rig,pose,dt);
 auto morph=[&](const wchar_t*alias,float value){auto i=state.rig.Description().morphAliases.find(alias);if(i!=state.rig.Description().morphAliases.end()){auto&key=pose.morphKeys.at(size_t(i->second));key.value=std::max(key.value,value);key.active=true;}};
 auto rotate=[&](const char*name,Quat q){const int b=state.rig.Bone(name);if(b>=0)pose.boneKeys[size_t(b)].rotation=Normalize(q*pose.boneKeys[size_t(b)].rotation);};
 if(input_.breath)rotate("spine",AxisAngle({1,0,0},.003f*std::sin(float(state.time)*1.7f)));
 const float blend=float(1-std::exp(-dt*8));currentYaw+=((input_.look&&input_.gazeActive?input_.gazeYaw:0)-currentYaw)*blend;currentPitch+=((input_.look&&input_.gazeActive?input_.gazePitch:0)-currentPitch)*blend;
 doze+=((input_.dozing?1.f:0.f)-doze)*float(1-std::exp(-dt*(input_.dozing?.6:2.5)));
 rotate("head",AxisAngle({0,1,0},currentYaw)*AxisAngle({1,0,0},-currentPitch+doze*.18f));
 float blink=0;if(input_.blink){const float t=std::fmod(float(state.time),3.7f);if(t>3.5f)blink=std::sin((t-3.5f)*15.707963f);}morph(L"まばたき",std::max(blink,doze));
 if(input_.mouthActive){const wchar_t*names[]={L"あ",L"い",L"う",L"え",L"お",L"ん"};for(size_t i=0;i<6;++i)morph(names[i],input_.mouth[i]);}
 switch(input_.expression){case 1:morph(L"にやり",.5f);morph(L"笑い",.25f);break;case 2:morph(L"あ",.4f);morph(L"びっくり",.6f);break;case 3:case 5:morph(L"困る",.5f);break;case 4:morph(L"怒り",.6f);break;case 6:morph(L"照れ",.5f);break;}
 state.original->evaluate(state.scene,pose,dt,input_.physics);Measure(state);
}
void Character::advance(double dt,const mmp::sdk::AvatarInput&input){input_=input;Update(dt);}
void Character::reset(){ResetPhysics();Update(0);}
void Character::SetPhysics(bool v){const bool previous=input_.physics;Avatar::SetPhysics(v);if(v&&!previous)ResetPhysics();}
void Character::SetPhysicsFilter(int v){Avatar::SetPhysicsFilter(v);current->original->setFilter(std::clamp(v,0,3));}
void Character::SetPhysicsQuality(int fps,int iterations){Avatar::SetPhysicsQuality(fps,iterations);current->original->setPhysicsQuality(std::clamp(fps,15,240),std::clamp(iterations,1,128));}
void Character::ResetPhysics(){current->original->resetPhysics();}
void Character::SetRootMotion(Vec3 v,Vec3 a){current->original->setRootMotion(v,a);}
void Character::SetGround(bool enabled,float height){current->original->setGround(enabled,height);}
bool Character::BonePosition(const std::string&name,Vec3&out)const{const int b=current->rig.Bone(name);if(b<0)return false;out=current->rig.NativeToHost(TransformPoint(current->scene.WorldMatrices().at(size_t(b)),{}));return true;}
mmp::sdk::AvatarFrame Character::render(const mmp::sdk::RenderRequest&r){
 using namespace qtapp;mmp::sdk::AvatarFrame frame;
 if(!renderer)renderer=std::make_unique<QtRenderer>(std::filesystem::path(QDir(QCoreApplication::applicationDirPath()).filePath("shaders/qt").toStdU16String()));
 renderer->setQuality(r.selfShadow,r.samples);renderer->setMotionBlur(r.motionBlur);renderer->setMaterialOptions(r.maximumTextureSize,r.outlineScale);renderer->setFrameOrigin(r.desktopPosition*r.dpr);
 Camera camera{r.yaw,r.height,r.distance,r.pan};if(r.fitModel)camera=QtRenderer::frameModel(*current,r.logicalSize,r.yaw);
 auto world=current->scene.WorldMatrices();auto point=[&](const char*name,Vec3&out){const int b=current->rig.Bone(name);if(b<0)return false;out=TransformPoint(world.at(size_t(b)),{});return true;};
 Vec3 support{};bool hasSupport=false;
 if(r.supportMode.startsWith("custom-"))hasSupport=true;
 else if(r.supportMode=="hang"){Vec3 l{},right{};if(point("leftHand",l)&&point("rightHand",right)){support=(l+right)*.5f;hasSupport=true;}else hasSupport=point("head",support);}
 else if(r.supportMode=="sit"){hasSupport=point("hip",support);support.y-=.065f;}
 if(hasSupport)camera.height=support.y+(r.supportMode.endsWith("hang")?-.50f:.20f);
 auto light=Lighting();const float az=r.lightAzimuth*std::numbers::pi_v<float>/180.f,el=r.lightElevation*std::numbers::pi_v<float>/180.f;light.direction={std::sin(az)*std::cos(el),std::sin(el),std::cos(az)*std::cos(el)};
 frame.image=renderer->render(*current,light,r.pixelSize(),camera);frame.revision=Revision();
 const auto normalized=[&](Vec3 p){const auto pixel=QtRenderer::projectPoint(*current,p,r.logicalSize,camera);return QPointF(pixel.x()/r.logicalSize.width(),pixel.y()/r.logicalSize.height());};
 Vec3 head{};if(point("head",head))frame.anchors.insert("head",normalized(head));if(hasSupport)frame.anchors.insert("support",normalized(support));return frame;
}
}
