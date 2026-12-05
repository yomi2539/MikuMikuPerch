// SPDX-License-Identifier: GPL-3.0-only
#include "QtTestSupport.hpp"
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/Conversation.hpp"
#include <QAction>
#include <QDir>
#include <QImage>
#include <cstdio>
using namespace mmp::qtapp;
using namespace mmptest;
int main(int argc,char **argv){QApplication app(argc,argv);ApplicationPaths paths(app,"MmpIdleTest");
    try {
        require(argc==5,"MODE MODEL SHADERS IDLE required");const QString mode=argv[1];
        auto actor=std::shared_ptr<mmp::Character>(openOriginalModel(std::filesystem::path(argv[2])));
        if(mode=="state") {
            actor->SetDozing(true);require(actor->Dozing(),"logical dozing state waits for a visual blend");
            actor->SetDozing(false);require(!actor->Dozing(),"logical wake state still follows the visual blend");
            return 0;
        }
        auto surface=std::make_unique<Surfaces>();auto *input=surface.get();input->idle=(mode=="album"||mode=="gravity")?0:mode=="unknown"?-1:300;
        if(mode=="sit"||mode=="travel"||mode=="album")input->windows={{"test-window",QRect(400,360,650,500),true,false}};
        DesktopPet pet(actor,std::filesystem::path(argv[3]),[] {}, std::move(surface));
        pet.setPetOptions(pet.height(),60,true,false,false,false,false,mode=="disabled");
        pet.motionController().setAutomatic(false);
        pet.findChild<QAction*>("petAutoWalk")->setChecked(mode=="sleep_walk");
        pet.findChild<QAction*>("petAutoPerch")->setChecked(mode=="travel");
        pet.show();
        Conversation chat(pet,actor,pet.motionController(),[&]{return pet.activity();},[&](int d){pet.startWalk(d);},[&]{pet.stand();});
        pet.setConversationHandlers([&]{chat.openTalk();},[&](bool head){chat.clicked(head);},[&](double dt){chat.tick(dt);},[&]{return chat.busy();});
        if(mode=="speaking")chat.say("This spoken line should keep the mascot awake while it is still being displayed.");
        if(mode=="input")chat.openTalk();
        if(mode=="motion") {QString error;require(pet.motionController().playVmd(QDir(argv[4]).filePath("kneebend.vmd"),error),"cannot play test VMD");}
        if(mode=="sit")pet.findChild<QAction*>("sitOnWindow")->trigger();
        if(mode=="album")pet.findChild<QAction*>("hangOnWindow")->trigger();
        if(mode=="gravity") {
            auto largeActor=std::shared_ptr<mmp::Character>(openOriginalModel(std::filesystem::path(argv[2])));
            DesktopPet large(largeActor,std::filesystem::path(argv[3]),[] {}, std::make_unique<Surfaces>());
            large.setPetOptions(300,60,true,false,false,false,false);large.motionController().setAutomatic(false);
            large.findChild<QAction*>("petAutoWalk")->setChecked(false);large.findChild<QAction*>("petAutoPerch")->setChecked(false);large.show();
            pet.setPetOptions(150,60,true,false,false,false,false);wait(100);pet.move(200,0);large.move(800,0);wait(500);
            const auto smallFall=pet.y(),largeFall=large.y();
            std::printf("scaled fall displacement: %d / %d\n",smallFall,largeFall);
            require(smallFall>20&&largeFall>smallFall*1.5&&largeFall<smallFall*2.5,"pixel gravity did not scale with model size");
            actor->SetDesktopGravity(false);pet.move(200,100);const auto placed=pet.pos();wait(300);
            require(pet.pos()==placed&&pet.activity()==PetActivity::Idle,"disabling desktop gravity did not stop an active fall");
            require(largeActor->DesktopGravityEnabled(),"desktop gravity switch changed another avatar");
            actor->SetDesktopGravity(true);wait(300);
            require(pet.y()>placed.y()+20,"re-enabling desktop gravity did not resume falling");
            actor->SetDesktopGravity(false);wait(50);const auto stopped=pet.pos();wait(300);
            require(pet.pos()==stopped&&pet.activity()==PetActivity::Idle,"disabled desktop gravity retained fall velocity");
            pet.startWalk(100);wait(200);
            require(pet.x()>stopped.x()&&pet.y()==stopped.y(),"walking without desktop gravity moved the avatar to the floor");
            return 0;
        }
        if(mode=="clip") {
            wait(100);
            const int normal=pet.width();
            require(pet.motionController().preview("clip:MOONWALK"),"built-in moonwalk preview did not start");
            waitUntil([&]{return pet.width()>normal;});
            pet.motionController().stop();
            waitUntil([&]{return pet.width()==normal;});
            QString error;
            require(pet.motionController().playVmd(QDir(argv[4]).filePath("moonwalk.vmd"),error),"local moonwalk VMD did not start");
            waitUntil([&]{return pet.width()>normal;});
            pet.motionController().stop();
            waitUntil([&]{return pet.width()==normal;});
            return 0;
        }
        const auto start=pet.pos();
        wait(1300);
        if(mode=="speaking"||mode=="input"||mode=="motion"||mode=="unknown"||mode=="disabled")
            require(!actor->Dozing(),"mascot fell asleep with speech, input, an opened VMD, unknown idle time or no-doze enabled");
        else if(mode=="sit"||mode=="wake") {
            require(actor->Dozing(),"a resting mascot did not doze after five idle minutes");
            input->idle=0;waitUntil([&]{return !actor->Dozing();});
        } else if(mode=="travel") {
            wait(2500);require(actor->Dozing()&&!pet.onWindow()&&pet.pos()==start,"sleeping mascot automatically travelled to a window");
        } else if(mode=="sleep_walk") {
            wait(13000);require(actor->Dozing()&&pet.pos()==start,"sleeping mascot automatically started a walk");
        } else if(mode=="album") {
            auto verify=[&] {
                require(pet.onWindow(),"hanging did not attach to test window");
                const auto window=input->windows.front().frame;
                const auto local=window.translated(-pet.confirmedGeometry().topLeft());
                require(!pet.inputRegion().intersects(local),"hidden hanging body still receives input");
                const auto image=pet.albumFrame();const auto rect=window.translated(-pet.albumGeometry().topLeft()).intersected(image.rect());
                require(!rect.isEmpty(),"no hanging body region to verify");
                int visible=0;
                for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x) {
                    const int alpha=qAlpha(image.pixel(x,y));
                    if(rect.contains(x,y))require(alpha==0,"album includes hanging body hidden behind the window on screen");
                    else visible+=alpha>0;
                }
                require(visible>20,"hanging face and hands vanished from album");
            };
            verify();input->windows.front().frame.translate(80,100);wait(250);verify();
            input->windows.clear();waitUntil([&]{return !pet.onWindow();});
        } else throw std::runtime_error("unknown idle scenario");
        std::puts("idle and visible-frame scenario passed");
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
