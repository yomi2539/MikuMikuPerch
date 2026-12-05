// SPDX-License-Identifier: GPL-3.0-only
#include <mmp/sdk/Plugin.hpp>
#include "PluginManager.hpp"
#include "DesktopPet.hpp"
#include "VmdMusicWindow.hpp"
#include "../qt/QtTestSupport.hpp"
#include <QFile>
#include <QTemporaryDir>
#include <QMouseEvent>
#include <QAction>
#include <QListWidget>
#include <QMenu>
#include <cstdio>
using namespace mmp::sdk;
using namespace mmp::qtapp;
using namespace mmptest;
class Services final:public HostServices {
 public:
 explicit Services(QString root):root(std::move(root)){}
 QString root;
 void openSource(const QUrl&,const QString&)override{}
 void notify(const QString&s)override{notices<<s;}
 AvatarRef avatar(const QString&)const override{return {};}
 bool validateFrame(const QString&,const AvatarRef&,QString*)override{return false;}
 QString applicationDirectory()const override{return root;}
 QString dataDirectory()const override{return root+"/data";}
 QString configurationDirectory()const override{return root+"/config";}
 QStringList notices;
};
int main(int argc,char**argv){QApplication app(argc,argv);ApplicationPaths paths(app,"Mmp2DDesktopTest");try{
 require(argc==2,"PLUGIN_DIRECTORY required");QTemporaryDir temp;Services services(temp.path());mmp::plugins::PluginManager manager(services);manager.discover({QString::fromLocal8Bit(argv[1])});
 const auto file=temp.filePath("character.soft2d");QFile source(file);require(source.open(QIODevice::WriteOnly),"cannot write source");source.close();
 QString error;auto avatar=manager.load(QUrl::fromLocalFile(file),[]{return false;},&error);require(bool(avatar),qPrintable(error));require(!avatar->humanoid()&&!avatar->motion(),"software plugin acquired a 3D/motion dependency");
 DesktopPet pet(avatar,std::filesystem::path("/missing-shaders"),[]{});pet.setPetOptions(200,30,true,false,false,false,false);pet.show();
 require(!pet.findChild<QAction*>("petAutoPerch")->isEnabled(),"2D avatar without sit/hang was offered automatic perching");
 require(!pet.findChild<QAction*>("petVmdMusicManager")->isEnabled(),"2D avatar without motion was offered VMD playback");
 waitUntil([&]{return !pet.albumFrame().isNull()&&pet.inputRegion().boundingRect().width()==pet.width()/2;});
 require(!pet.inputRegion().contains(QPoint(1,1)),"software avatar intercepted a transparent corner");
 require(pet.inputRegion().contains(QPoint(pet.width()/2,pet.height()*3/4)),"software avatar body has no input region");
 const auto head=pet.speechHead()-pet.confirmedGeometry().topLeft();require(std::abs(head.y()-pet.height()/2)<=2,"2D speech head ignored frame anchors and ground offset");
 avatar->SetMouth({1,0,0,0,0,0},true);wait(80);require(avatar->input().mouthActive&&avatar->input().mouth[0]==1,"2D avatar lost host mouth state");
 const auto feet=pet.confirmedGeometry().bottom();pet.setScaleReference(200,100);pet.setPetOptions(220,30,true,false,false,false,false);wait(60);require(pet.confirmedGeometry().bottom()==feet,"2D scaling moved the desktop feet");
 require(!pet.albumFrame().isNull(),"2D snapshot failed");
 require(avatar->DesktopGravityEnabled(),"desktop gravity must be enabled by default");
 avatar->SetDesktopGravity(false);pet.move(180,120);const auto placed=pet.pos();wait(160);
 require(pet.pos()==placed&&avatar->input().activity=="idle","2D avatar did not retain its free desktop placement");
 waitUntil([&]{return std::abs(avatar->input().desktopVelocity.x())<1;},2000);
 const QPointF hit(pet.width()/2.,pet.height()*.75);
 QMouseEvent press(QEvent::MouseButtonPress,hit,pet.mapToGlobal(hit.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&pet,&press);wait(40);
 pet.move(pet.x()+40,pet.y());wait(70);require(avatar->input().desktopVelocity.x()>1,"2D avatar received no desktop drag velocity");
 const QPointF dragHit=hit+QPointF(80,60);
 QMouseEvent drag(QEvent::MouseMove,dragHit,pet.mapToGlobal(dragHit.toPoint()),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&pet,&drag);
 require(pet.activity()==PetActivity::Held,"2D drag did not enter the held state");
 const auto dropped=pet.pos();
 QMouseEvent release(QEvent::MouseButtonRelease,hit,pet.mapToGlobal(hit.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&pet,&release);wait(300);
 require(pet.pos()==dropped&&avatar->input().activity=="idle","2D avatar fell after releasing a drag with desktop gravity disabled");
 VmdMusicWindow unsupported(static_cast<MotionPlayback*>(nullptr),[]{});require(unsupported.findChild<QListWidget*>("vmdMusicCharacters")->count()==0,"music manager synthesized an unsupported 2D owner target");
 auto seated=manager.load(QUrl::fromLocalFile(file),[]{return false;},&error,"fixture.seated");require(bool(seated),qPrintable(error));
 auto surfaces=std::make_unique<Surfaces>();surfaces->windows={{"edge",QRect(100,500,800,300),true}};
 DesktopPet sitting(seated,std::filesystem::path("/missing-shaders"),[] {},std::move(surfaces));sitting.setPetOptions(200,30,true,false,false,false,false);sitting.show();
 QMetaObject::invokeMethod(sitting.actionsMenu(),"aboutToShow");require(sitting.findChild<QAction*>("sitOnWindow")->isEnabled(),"seated 2D capability was unavailable");
 sitting.findChild<QAction*>("sitOnWindow")->trigger();wait(120);require(sitting.onWindow()&&seated->input().activity=="sit","perched 2D avatar received idle instead of sit");
 std::puts("Actual dynamic 2D plugin: desktop frame, alpha input, anchors, mouth, scale and snapshot passed");
 }catch(const std::exception&e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
