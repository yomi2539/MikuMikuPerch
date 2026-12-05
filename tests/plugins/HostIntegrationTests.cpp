// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopSession.hpp"
#include "DesktopPet.hpp"
#include "../qt/QtTestSupport.hpp"
#include <QAction>
#include <QMenu>
#include <QComboBox>
#include <QPushButton>
#include <QPointer>
#include <QSettings>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
using namespace mmp::qtapp;
using namespace perchtest;
namespace {
QList<DesktopPet*> pets(){
    QList<DesktopPet*> result;
    for(auto*window:QApplication::topLevelWidgets())
        if(auto*pet=dynamic_cast<DesktopPet*>(window))result<<pet;
    return result;
}
bool containsValues(const QJsonValue&value,const QJsonObject&expected){
    if(value.isObject()){
        const auto object=value.toObject();bool match=true;
        for(auto it=expected.begin();it!=expected.end();++it)match&=object.value(it.key())==it.value();
        if(match)return true;
        for(auto it=object.begin();it!=object.end();++it)if(containsValues(it.value(),expected))return true;
    }else if(value.isArray())for(const auto&child:value.toArray())if(containsValues(child,expected))return true;
    return false;
}
}
int main(int argc,char**argv){
    QApplication app(argc,argv);ApplicationPaths paths(app,"MmpHostIntegrationTest");
    try {
        require(argc==2,"A plugin-owned integration recipe is required");
        QFile file(QString::fromLocal8Bit(argv[1]));require(file.open(QIODevice::ReadOnly),"Cannot read integration recipe");
        QJsonParseError issue;auto document=QJsonDocument::fromJson(file.readAll(),&issue);
        require(issue.error==QJsonParseError::NoError&&document.isObject(),"Invalid integration recipe");
        const auto recipe=document.object();
        auto text=[&](const char*key){auto value=recipe.value(key).toString();require(!value.isEmpty(),key);return value;};
        qputenv("MMP_PLUGIN_PATH",text("pluginRoot").toUtf8());
        QSettings config(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);
        config.setValue("Mascot/Language","zh_CN");config.setValue("Mascot/AutoBehavior",false);
        config.setValue("Mascot/WindowMode",false);config.setValue("Mascot/UpdateCheck",false);
        config.setValue("Mascot/AlbumHotkey",0);config.setValue("talk/initiative",false);config.sync();
        QPointer<QWidget> extensionWindow;
        const auto source=QFileInfo(text("source")).absoluteFilePath();
        {
            DesktopSession session{std::filesystem::path(text("shaders").toStdU16String())};
            session.load(std::filesystem::path(source.toStdU16String()),false);
            waitUntil([]{return pets().size()==1;},15000);
            auto*pet=pets().front();require(!pet->albumFrame().isNull(),"Plugin avatar produced no desktop frame");
            pet->move(170,pet->y());const auto x=pet->x();
            QAction*command=nullptr;
            for(auto*action:pet->actionsMenu()->actions())if(action->data().toString()==text("command"))command=action;
            require(command,"Plugin avatar command not registered in host menu");command->trigger();
            const auto property=text("windowProperty").toUtf8();
            waitUntil([&]{for(auto*window:QApplication::topLevelWidgets())if(window->property(property.constData()).isValid())extensionWindow=window;return bool(extensionWindow);});
            auto*selector=extensionWindow->findChild<QComboBox*>(text("selector"));require(selector,"Plugin selector missing");
            const auto selected=selector->findData(recipe.value("selectorValue").toVariant());
            require(selected>=0,"Plugin fixture selection missing");selector->setCurrentIndex(selected);
            auto*apply=extensionWindow->findChild<QPushButton*>(text("apply"));require(apply,"Plugin apply command missing");
            waitUntil([&]{return apply->isEnabled();},15000);apply->click();
            const QDir saves(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(text("saveDirectory")));
            const auto expected=recipe.value("saveContains").toObject();require(!expected.isEmpty(),"Save verification values missing");
            waitUntil([&]{
                for(const auto&name:saves.entryList({text("savePattern")},QDir::Files)){
                    QFile save(saves.filePath(name));if(!save.open(QIODevice::ReadOnly))continue;
                    const auto saved=QJsonDocument::fromJson(save.readAll());
                    if(saved.isObject()&&containsValues(saved.object(),expected))return true;
                }return false;
            },15000);
            require(pet->x()==x&&pets().size()==1,"Plugin apply changed actor position or slot");
            config.sync();require(config.value("Mascot/Model").toString()==source,"Host persisted a different plugin source");
        }
        wait(60);require(!extensionWindow&&pets().isEmpty(),"Host retirement left plugin windows or actors alive");
        std::puts("Plugin-owned recipe: host load, frame, command, apply, save, position and UI teardown passed");
    }catch(const std::exception&error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
