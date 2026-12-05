// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopSession.hpp"
#include "DesktopPet.hpp"
#include "services/ConversationApi.hpp"
#include "pmx/OriginalModel.hpp"
#include "QtTestSupport.hpp"
#include <QApplication>
#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QTimer>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
#include <atomic>
#include <stdexcept>
using namespace mmp::qtapp;
namespace {
void require(bool b,const char *why){if(!b)throw std::runtime_error(why);}
QList<DesktopPet*> pets(){QList<DesktopPet*> all;for(auto *w:QApplication::topLevelWidgets())if(auto *p=dynamic_cast<DesktopPet*>(w))all<<p;return all;}
bool loading(){for(auto *w:QApplication::topLevelWidgets())if(auto *p=qobject_cast<QProgressDialog*>(w);p&&p->isVisible())return true;return false;}
void wait(const std::function<bool()> &ready,const char *message="session did not finish loading"){QElapsedTimer clock;clock.start();while(!ready()&&clock.elapsed()<8000){QApplication::processEvents();QThread::msleep(2);}require(ready(),message);}
DesktopPet *petFor(const QString &file){for(auto *p:pets())if(p->modelPath()==file)return p;return nullptr;}
bool samePath(const std::filesystem::path &native,const QString &file){
    return QFileInfo(QString::fromStdU16String(native.u16string())).canonicalFilePath()==
           QFileInfo(file).canonicalFilePath();
}
}
int main(int argc,char **argv){
    QTemporaryDir temp;qputenv("XDG_CONFIG_HOME",temp.path().toUtf8());qputenv("XDG_DATA_HOME",temp.path().toUtf8());
    QApplication app(argc,argv);perchtest::ApplicationPaths paths(app,"PerchDesktopSessionTest");
    try {
        require(argc==4,"SCENARIO MODEL SHADERS required");
        const QString scenario=argv[1];
        QSettings config(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);
        config.setValue("Mascot/AutoBehavior",false);if(scenario!="defaults")config.setValue("Mascot/WindowMode",false);config.setValue("Mascot/AlbumHotkey",0);config.setValue("Mascot/UpdateCheck",false);config.setValue("talk/initiative",false);config.sync();
        const QString model=QFileInfo(QString::fromLocal8Bit(argv[2])).absoluteFilePath();
        if(scenario=="startup_order") {
            const auto peerFile=temp.filePath("peer.pmx");require(QFile::copy(model,peerFile),"cannot copy peer model");
            for(const QString texture:{"pmx-fixture-base.png","pmx-fixture-sphere.png"})require(QFile::copy(QDir(QFileInfo(model).absolutePath()).filePath(texture),temp.filePath(texture)),"cannot copy texture");
            config.setValue("talk/api",true);config.setValue("talk/apiPort",0);
            config.setValue("Mascot/X",111);config.setValue("Mascot2/X",777);config.sync();
            struct Gate { std::atomic_bool releaseFirst=false,secondDone=false; };
            auto gate=std::make_shared<Gate>();
            DesktopSession ordered{std::filesystem::path(argv[3]),nullptr,[gate,model,peerFile](const std::filesystem::path &path) {
                if(samePath(path,model)) {
                    QElapsedTimer timeout;timeout.start();
                    while(!gate->releaseFirst&&timeout.elapsed()<8000)QThread::msleep(2);
                }
                auto result=openOriginalModel(path);
                if(samePath(path,peerFile))gate->secondDone=true;
                return result;
            }};
            ordered.load(model.toStdU16String(),false);ordered.load(peerFile.toStdU16String(),false);
            wait([&]{return gate->secondDone.load();});
            QElapsedTimer delivered;delivered.start();wait([&]{return delivered.elapsed()>200;});
            gate->releaseFirst=true;wait([]{return !loading()&&pets().size()==2;});
            QNetworkAccessManager client;client.setProxy(QNetworkProxy::NoProxy);
            auto *reply=client.get(QNetworkRequest(QUrl("http://127.0.0.1:"+QString::number(ConversationApi::instance().port())+"/state")));
            wait([&]{return reply->isFinished();});
            const auto characters=QJsonDocument::fromJson(reply->readAll()).object()["characters"].toArray();reply->deleteLater();
            require(characters.size()==2&&QFileInfo(characters[0].toObject()["model"].toString()).absoluteFilePath()==model&&QFileInfo(characters[1].toObject()["model"].toString()).absoluteFilePath()==peerFile,"concurrent startup changed API character order");
            require(petFor(model)->x()==111&&petFor(peerFile)->x()==777,"concurrent startup applied another model's saved position");
            const auto replacementFile=temp.filePath("replacement.pmx");require(QFile::copy(model,replacementFile),"cannot copy replacement model");
            ordered.load(replacementFile.toStdU16String(),false,1);
            wait([&]{return !loading()&&petFor(replacementFile)&&!petFor(model);});
            auto *after=client.get(QNetworkRequest(QUrl("http://127.0.0.1:"+QString::number(ConversationApi::instance().port())+"/state")));
            wait([&]{return after->isFinished();});
            const auto replaced=QJsonDocument::fromJson(after->readAll()).object()["characters"].toArray();after->deleteLater();
            require(replaced.size()==2&&QFileInfo(replaced[0].toObject()["model"].toString()).absoluteFilePath()==replacementFile&&QFileInfo(replaced[1].toObject()["model"].toString()).absoluteFilePath()==peerFile,"replacement changed concurrent startup API order");
            require(petFor(replacementFile)->x()==111&&petFor(peerFile)->x()==777,"replacement changed concurrent startup position slots");
            config.sync();require(config.value("Mascot/Model").toString()==replacementFile&&config.value("Mascot2/Model").toString()==peerFile,"concurrent startup saved models in a different order from API slots");
            return 0;
        }
        if(scenario=="pending_cancel"||scenario=="pending_failure") {
            const auto peerFile=temp.filePath("peer.pmx"),replacementFile=temp.filePath("replacement.pmx");
            require(QFile::copy(model,peerFile)&&QFile::copy(model,replacementFile),"cannot copy concurrent replacement models");
            for(const QString texture:{"pmx-fixture-base.png","pmx-fixture-sphere.png"})require(QFile::copy(QDir(QFileInfo(model).absolutePath()).filePath(texture),temp.filePath(texture)),"cannot copy texture");
            auto release=std::make_shared<std::atomic_bool>(false);
            DesktopSession concurrent{std::filesystem::path(argv[3]),nullptr,[release,peerFile,scenario](const std::filesystem::path &path) {
                if(samePath(path,peerFile)) {
                    QElapsedTimer timeout;timeout.start();while(!*release&&timeout.elapsed()<8000)QThread::msleep(2);
                    if(scenario=="pending_failure")throw std::runtime_error("intentional loading failure");
                }
                return openOriginalModel(path);
            }};
            concurrent.load(model.toStdU16String(),false);wait([]{return !loading()&&pets().size()==1;});
            concurrent.load(peerFile.toStdU16String(),false);
            concurrent.load(replacementFile.toStdU16String(),false,1);wait([&]{return petFor(replacementFile)&&!petFor(model);});
            QTimer dismiss;
            QObject::connect(&dismiss,&QTimer::timeout,[]{if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))box->accept();});
            if(scenario=="pending_cancel") {
                for(auto *w:QApplication::topLevelWidgets())if(auto *progress=qobject_cast<QProgressDialog*>(w);progress&&progress->isVisible())progress->cancel();
            } else dismiss.start(10);
            *release=true;wait([]{return !loading()&&!QApplication::activeModalWidget();});
            config.sync();require(config.value("Mascot/Model").toString()==replacementFile,"successful replacement was not saved when unrelated loading ended without success");
            require(config.value("Mascot2/Model").toString().isEmpty(),"canceled or failed model was persisted");
            return 0;
        }
        DesktopSession session{std::filesystem::path(argv[3])};
        if(scenario=="api"){config.setValue("talk/api",true);config.setValue("talk/apiPort",0);config.sync();}
        session.load(model.toStdU16String(),false);
        if(scenario=="pending")session.load(model.toStdU16String(),false);
        wait([]{return !loading()&&!pets().isEmpty();});
        if(scenario=="loaded")require(pets().front()->findChild<QSystemTrayIcon*>("petTray")->contextMenu()->actions()==pets().front()->actionsMenu()->actions(),"single-character tray omitted actions added during session setup");
        if(scenario=="defaults")require(!pets().front()->findChild<QAction*>("petAutoPerch")->isChecked(),"automatic window following defaults on instead of the original off");
        if(scenario=="loaded") {session.load(model.toStdU16String(),false);wait([]{return !loading();});}
        if(scenario=="alias") {
#ifdef Q_OS_WIN
            const auto alias=model.toUpper();
#else
            const auto alias=temp.filePath("alias.pmx");require(QFile::link(model,alias),"cannot create model symlink");
#endif
            session.load(alias.toStdU16String(),false);wait([]{return !loading();});
        }
        if(scenario!="replace"&&scenario!="api"&&scenario!="modal")require(pets().size()==1,"the same loaded/loading model was added twice");
        else {
            auto copy=[&](const char *name){const auto path=temp.filePath(name);require(QFile::copy(model,path),"cannot copy model");return path;};
            for(const QString texture:{"pmx-fixture-base.png","pmx-fixture-sphere.png"})require(QFile::copy(QDir(QFileInfo(model).absolutePath()).filePath(texture),temp.filePath(texture)),"cannot copy texture");
            QPointer<QMenu> firstMenu=petFor(model)->actionsMenu();
            const auto peerFile=copy("peer.pmx"),replacementFile=copy("replacement.pmx");
            session.load(peerFile.toStdU16String(),false);wait([]{return !loading()&&pets().size()==2;});
            require(firstMenu,"adding another character destroyed the first character menu through tray ownership");
            auto *first=petFor(model),*peer=petFor(peerFile);require(first&&peer,"missing original pair");
            first->move(111,first->y());const auto before=first->confirmedGeometry();const auto peerX=peer->x();
            QPointer<DesktopPet> old=first;
            if(scenario=="modal") {
                bool retained=false;
                QTimer::singleShot(0,[&]{session.load(replacementFile.toStdU16String(),false,1);});
                QTimer::singleShot(500,[&]{retained=old && !petFor(replacementFile);if(auto *modal=QApplication::activeModalWidget())qobject_cast<QDialog*>(modal)->reject();});
                first->findChild<QAction*>("petConfigureTalk")->trigger();
                require(retained,"model replacement destroyed a character while its settings dialog was executing");
            } else session.load(replacementFile.toStdU16String(),false,1);
            wait([&]{return !old&&!loading();});
            auto *replacement=petFor(replacementFile);require(replacement,"replacement model missing");
            require(replacement->confirmedGeometry().topLeft()==before.topLeft(),"replacing a character did not preserve its current position");
            if(scenario=="api") {
                QNetworkAccessManager client;client.setProxy(QNetworkProxy::NoProxy);
                auto call=[&](const QString &route,QByteArray body=QByteArray{}) {
                    QNetworkRequest request(QUrl("http://127.0.0.1:"+QString::number(ConversationApi::instance().port())+route));
                    request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
                    auto *reply=body.isEmpty()?client.get(request):client.post(request,body);
                    wait([&]{return reply->isFinished();});require(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200,"session API request failed");
                    const auto object=QJsonDocument::fromJson(reply->readAll()).object();reply->deleteLater();return object;
                };
                const auto characters=call("/state")["characters"].toArray();require(characters.size()==2,"missing API characters");
                require(QFileInfo(characters[0].toObject()["model"].toString()).absoluteFilePath()==QFileInfo(replacementFile).absoluteFilePath()&&QFileInfo(characters[1].toObject()["model"].toString()).absoluteFilePath()==QFileInfo(peerFile).absoluteFilePath(),"API character numbers changed after replacing character one");
                const auto initial=replacement->x(),peerInitial=peer->x();
                call("/walk",R"({"character":1,"dx":50})");wait([&]{return replacement->x()>initial+3;});
                require(peer->x()==peerInitial,"character-one API command affected the peer");
                return 0;
            }
            // Periodic saves must still associate character 1/2 positions with their model slots.
            // The 5s autosave only writes changed slots and can fire mid-replacement; wait for
            // a later save to persist the settled mapping instead of racing one snapshot.
            wait([&]{config.sync();return config.value("Mascot/Model").toString()==replacementFile
                    && config.value("Mascot2/Model").toString()==peerFile
                    && config.value("Mascot/X").toInt()==111 && config.value("Mascot2/X").toInt()==peerX;},
                 "desktop tool slot order changed on replacement");
        }
        std::puts("desktop session identity, concurrent loading and replacement scenario passed");
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
