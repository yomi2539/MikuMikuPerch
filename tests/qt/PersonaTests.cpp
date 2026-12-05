// SPDX-License-Identifier: GPL-3.0-only
#include "QtTestSupport.hpp"
#include "PetMotion.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/Conversation.hpp"
#include "services/DesktopToolsPlatform.hpp"
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSettings>
#include <QNetworkProxy>
#include <cstdio>
#include <QWidget>
using namespace mmp::qtapp;
using namespace perchtest;
int main(int argc,char **argv){QApplication app(argc,argv);ApplicationPaths paths(app,"PerchPersonaTest");
    try {
        require(argc==3,"MODE MODEL required");const QString mode=argv[1];
        auto actor=std::shared_ptr<mmp::Character>(openOriginalModel(std::filesystem::path(argv[2])));
        QSettings config(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);
        config.setValue("talk/model","test");config.setValue("talk/initiative",false);
        setDesktopLanguage(mode=="name"?"en":mode);
        QTcpServer server;require(server.listen(QHostAddress::LocalHost),"cannot start local model");
        config.setValue("talk/endpoint","http://127.0.0.1:"+QString::number(server.serverPort())+"/v1");config.sync();
        QString prompt;
        QObject::connect(&server,&QTcpServer::newConnection,&app,[&]{auto *socket=server.nextPendingConnection();
            QObject::connect(socket,&QTcpSocket::readyRead,socket,[&,socket]{auto bytes=socket->peek(65536);const auto end=bytes.indexOf("\r\n\r\n");if(end<0)return;int length=0;for(auto line:bytes.first(end).split('\n'))if(line.toLower().startsWith("content-length:"))length=line.mid(15).trimmed().toInt();if(bytes.size()<end+4+length)return;socket->readAll();prompt=QJsonDocument::fromJson(bytes.mid(end+4,length)).object()["messages"].toArray().first().toObject()["content"].toString();const QByteArray body=R"({"choices":[{"message":{"content":"hello"}}]})";socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);socket->disconnectFromHost();});
            QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
        });
        QWidget pet;PetMotion motion;Conversation chat(pet,actor,motion,[]{return PetActivity::Idle;},[](int){},[]{});
        if(mode=="name")require(chat.name()==(QString::fromLocal8Bit(argv[2]).endsWith(".pmx")?"Fixture":"Synthetic host fixture"),"default character name does not use the model/profile name");
        else {
            if(mode=="ja")require(chat.persona().contains(QStringLiteral("デスクトップ")),"default persona ignores the selected Japanese language");
            if(mode=="en")require(chat.persona().contains("mascot"),"default persona ignores the selected English language");
            chat.talk("Please say hello.");waitUntil([&]{return !prompt.isEmpty();});
            const QString language=mode=="ja"?"Japanese":mode=="en"?"English":"Simplified Chinese";
            require(prompt.contains(language),"model prompt does not request the selected UI language");
        }
        std::puts("model name and selected conversation language passed");
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
