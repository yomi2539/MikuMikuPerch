// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/DesktopTools.hpp"
#include <QApplication>
#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTemporaryDir>
#include <QThread>
#include <QWheelEvent>
#include <cstdio>
#include <cmath>
#include <stdexcept>
using namespace mmp::qtapp;
namespace {
void require(bool condition,const char *message){if(!condition)throw std::runtime_error(message);}
void wait(int milliseconds){QElapsedTimer timer;timer.start();while(timer.elapsed()<milliseconds){QApplication::processEvents();QThread::msleep(2);}}
void wheel(DesktopPet &pet,int angle){const auto local=QPointF(pet.rect().center());QWheelEvent event(local,pet.mapToGlobal(local.toPoint()),{},QPoint(0,angle),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);QApplication::sendEvent(&pet,&event);}
void mouse(DesktopPet &pet,QEvent::Type type,QPoint offset={}) {
    const QPointF local=pet.rect().center()+offset;
    const auto button=type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton;
    const auto buttons=type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton;
    QMouseEvent event(type,local,pet.mapToGlobal(local.toPoint()),button,buttons,Qt::NoModifier);QApplication::sendEvent(&pet,&event);
}
}
int main(int argc,char **argv){
    QTemporaryDir temp;qputenv("XDG_CONFIG_HOME",temp.path().toUtf8());qputenv("XDG_DATA_HOME",temp.path().toUtf8());
    QApplication app(argc,argv);app.setApplicationName("PerchInteractionTest");app.setOrganizationName("");app.setQuitOnLastWindowClosed(false);
    try {
        require(argc==4,"MODE MODEL SHADERS required");
        QSettings settings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);
        settings.setValue("Mascot/AutoBehavior",false);settings.setValue("Mascot/WindowMode",false);settings.setValue("Mascot/AlbumHotkey",0);
        const QString mode=QString::fromLocal8Bit(argv[1]);
        if(mode=="limits"||mode=="backing")settings.setValue("Mascot/Scale",590);
        if(mode=="backing")settings.setValue("Mascot/Height",4000);
        auto actor=std::shared_ptr<mmp::Character>(openOriginalModel(std::filesystem::path(argv[2])));
        int detailsOpens=0;
        DesktopPet pet(actor,std::filesystem::path(argv[3]),[&]{++detailsOpens;});
        DesktopTools tools;tools.bind(pet,[]{},[]{});
        if(mode=="backing") {
            wheel(pet,120);require(pet.height()==24000,"large backing resolution changed nominal 600% size");
            pet.setQuality(false,1);pet.validateFrame(actor);
            QtRenderer renderer{std::filesystem::path(argv[3])};renderer.setQuality(false,1);
            const auto state=actor->CurrentState();const auto view=QtRenderer::frameModel(*state,pet.size());
            const auto one=renderer.render(*state,actor->Lighting(),pet.size(),view);
            const auto two=renderer.render(*state,actor->Lighting(),pet.size()*2,view);
            require(!one.isNull()&&!two.isNull()&&two.width()<=4096&&two.height()<=4096,"large or high-DPI frame exceeds bounded backing resolution");
            require(std::abs(double(two.width())/two.height()-.8)<.001,"bounded backing resolution changed aspect ratio");
            auto turned=view;turned.yaw=35;
            const auto next=renderer.render(*state,actor->Lighting(),pet.size()*2,turned);
            require(next!=two,"large-scale frames stopped updating");
            return 0;
        }
        pet.show();
        if(mode=="wheel") {
            auto secondActor=std::shared_ptr<mmp::Character>(openOriginalModel(std::filesystem::path(argv[2])));
            DesktopPet second(secondActor,std::filesystem::path(argv[3]),[]{});tools.bind(second,[]{},[]{});second.show();
            const auto soles=pet.geometry().bottom(),otherSoles=second.geometry().bottom();
            wheel(pet,120);require(pet.height()==330 && second.height()==330,"one wheel notch must set all pets to 110%, not multiply by 1.12");
            require(pet.geometry().bottom()==soles && second.geometry().bottom()==otherSoles,"shared scaling moved the feet");
            wheel(second,120);require(pet.height()==360 && second.height()==360,"second wheel notch must set 120%, not compound the previous scale");
            wheel(pet,-120);require(pet.height()==330,"reverse wheel must subtract ten percentage points");
            wheel(pet,60);require(pet.height()==330,"half a wheel notch changed scale before a whole notch accumulated");
            wheel(pet,60);require(pet.height()==360,"two half notches must accumulate to one ten-percent step");
        } else if(mode=="limits") {
            wheel(pet,120);require(settings.value("Mascot/Scale").toInt()==600 && pet.height()==1800,"600% was limited to viewport height or 720 pixels");
            wheel(pet,120);require(settings.value("Mascot/Scale").toInt()==600,"scale exceeded the original 600% limit");
            for(int i=0;i<70;++i)wheel(pet,-120);
            require(settings.value("Mascot/Scale").toInt()==50 && pet.height()==150,"wheel did not stop at 50%");
        } else if(mode=="click") {
            int clicks=0,talks=0;pet.setConversationHandlers([&]{++talks;},[&](bool){++clicks;},[](double){});
            mouse(pet,QEvent::MouseButtonPress);mouse(pet,QEvent::MouseButtonRelease);
            require(clicks==0,"single-click reaction fired before the double-click interval");
            wait(QApplication::doubleClickInterval()+80);require(clicks==1,"confirmed single click did not fire exactly once");
            clicks=0;mouse(pet,QEvent::MouseButtonPress);mouse(pet,QEvent::MouseButtonRelease);mouse(pet,QEvent::MouseButtonDblClick);mouse(pet,QEvent::MouseButtonRelease);
            wait(QApplication::doubleClickInterval()+80);require(clicks==0 && talks==1,"double click did not cancel the first click reaction");
            mouse(pet,QEvent::MouseButtonPress);mouse(pet,QEvent::MouseButtonRelease);
            mouse(pet,QEvent::MouseButtonPress);mouse(pet,QEvent::MouseMove,{40,0});mouse(pet,QEvent::MouseButtonRelease,{40,0});
            wait(QApplication::doubleClickInterval()+80);require(clicks==0,"drag did not cancel a pending click");
        } else if(mode=="tray") {
            int talks=0;pet.setConversationHandlers([&]{++talks;},[](bool){},[](double){});
            auto *tray=pet.findChild<QSystemTrayIcon*>("petTray");require(tray,"missing tray");
            QMetaObject::invokeMethod(tray,"activated",Q_ARG(QSystemTrayIcon::ActivationReason,QSystemTrayIcon::Trigger));
            QMetaObject::invokeMethod(tray,"activated",Q_ARG(QSystemTrayIcon::ActivationReason,QSystemTrayIcon::DoubleClick));
            wait(QApplication::doubleClickInterval()+80);
            require(talks==1 && detailsOpens==0,"tray double click also opened the single-click avatar action");
        } else throw std::runtime_error("unknown interaction scenario");
        std::puts("original interaction scenario passed");
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
