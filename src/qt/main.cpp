// SPDX-License-Identifier: GPL-3.0-only
#include "Character.hpp"
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/Conversation.hpp"
#include "services/DesktopTools.hpp"
#include "services/DesktopToolsPlatform.hpp"
#include "services/GraphicsDevice.hpp"
#include "services/Updates.hpp"
#include <QAction>
#include <QMenu>
#include "PluginManager.hpp"
#include "PmxProvider.hpp"
#include <mmp/sdk/HostServices.hpp>

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QCommandLineParser>
#include <QDir>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QTemporaryDir>
#include <QLockFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtConcurrentRun>
#include <cstdio>
#include <cwctype>
#include <algorithm>
#include <utility>

#include "DesktopSession.hpp"

using namespace mmp;
using namespace mmp::qtapp;
namespace fs = std::filesystem;


namespace {
class SnapshotServices final:public mmp::sdk::HostServices {
 QTemporaryDir data;
 public:
 void openSource(const QUrl&,const QString&)override{}
 void notify(const QString&s)override{qWarning("%s",qPrintable(s));}
 mmp::sdk::AvatarRef avatar(const QString&)const override{return {};}
 bool validateFrame(const QString&,const mmp::sdk::AvatarRef&,QString*)override{return false;}
 QString applicationDirectory()const override{return QCoreApplication::applicationDirPath();}
 QString dataDirectory()const override{
  if(!data.isValid())throw AssetError("Cannot create snapshot data directory");
  return data.path();
 }
 QString configurationDirectory()const override{return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);}
};
}
int main(int argc, char **argv)
{
#ifdef Q_OS_LINUX
    // XWayland supports absolute placement for walking and landing on the desktop.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM") && !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") &&
        !qEnvironmentVariableIsEmpty("DISPLAY"))
        qputenv("QT_QPA_PLATFORM", "xcb");
#endif
    QCoreApplication::setApplicationName("MikuMikuPerch");
    selectLinuxRenderDevice();
    QApplication app(argc, argv);
    app.setApplicationName("MikuMikuPerch");
    app.setApplicationVersion(QString::fromLatin1(PERCH_APP_VERSION));
    app.setProperty("buildRevision", QString::fromLatin1(PERCH_BUILD_REVISION));
    app.setOrganizationName(QString());
    initializeDesktopLanguage();
    QCommandLineParser parser;
    parser.setApplicationDescription(QObject::tr("MikuMikuPerch 桌面角色"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"model", QObject::tr("角色配置文件"), "profile"});
    parser.addOption({"plugin-command",QObject::tr("执行插件命令或 manage"),"plugin/command"});
    parser.addOption({"snapshot", QObject::tr("渲染透明 PNG 后退出"), "png"});
    parser.addOption({"frames", QObject::tr("截图前以 60 Hz 播放的帧数"), "count", "0"});
    parser.addOption({"rest-pose", QObject::tr("截图姿势 (sit, hang, lie)"), "pose"});
    parser.addOption({"gesture", QObject::tr("截图时播放指定小动作"), "key"});
    parser.addOption({"motion", QObject::tr("截图时播放本地 VMD 动作"), "vmd"});
    parser.addPositionalArgument("frames",QObject::tr("截图帧数，可改用 --frames"),"[frames]");
    parser.process(app);
    const QDir directory(QCoreApplication::applicationDirPath());
    const auto shaders = fs::path(directory.filePath("shaders/qt").toStdU16String());
    QString input = parser.value("model");
    if (input.isEmpty() && parser.isSet("snapshot")) return 2;
    try
    {
        const fs::path profile(input.toStdU16String());
        if (parser.isSet("snapshot"))
        {
            bool valid = false;
            const auto frames = (!parser.isSet("frames") && !parser.positionalArguments().isEmpty() ? parser.positionalArguments().first() : parser.value("frames")).toInt(&valid);
            if (!valid || frames < 0 || frames > 36000) throw AssetError("无效的动画帧数。");
            SnapshotServices host;mmp::plugins::PluginManager plugins(host);plugins.registerBuiltin(std::make_shared<PmxProvider>());
            QStringList paths{directory.filePath("plugins"),QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("plugins")};paths.append(qEnvironmentVariable("MMP_PLUGIN_PATH").split(QDir::listSeparator(),Qt::SkipEmptyParts));plugins.discover(paths);
            QString issue;auto character=plugins.load(QUrl::fromLocalFile(QFileInfo(input).absoluteFilePath()),[]{return false;},&issue);if(!character)throw AssetError(issue.toStdString());
            character->SetProcedural(false, false, false);
            PetMotion motion;
            motion.setAutomatic(false);
            const auto rest=parser.value("rest-pose");
            if(!rest.isEmpty() && rest!="sit" && rest!="hang" && rest!="lie")throw AssetError("Invalid rest pose");
            const auto activity=rest=="sit"?PetActivity::Sit:rest=="hang"?PetActivity::Hang:rest=="lie"?PetActivity::Lie:PetActivity::Idle;
            motion.setActivity(activity);
            // Gestures resolve against the actual model bones. Bind at time zero
            // before accepting a manual preview, just as the live desktop does.
            auto*h=character->humanoid();if(h)h->Update(0,[&](RigBridge &rig,RigPose &pose,double dt){motion.apply(rig,pose,dt);});
            if(parser.isSet("gesture") && !motion.preview(parser.value("gesture")))throw AssetError("Unknown gesture");
            QString motionError;
            if(parser.isSet("motion") && !motion.playVmd(parser.value("motion"),motionError))throw AssetError(motionError.toStdString());
            const bool animate=h!=nullptr;
            for(int i=0;i<frames;++i) {
                if(animate)h->Update(1.0/60,[&](RigBridge &rig,RigPose &pose,double dt){motion.apply(rig,pose,dt);});
                else character->Update(1.0/60);
            }
            mmp::sdk::RenderRequest request;request.logicalSize={900,1200};request.fitModel=true;
            auto rendered=character->render(request);if(!rendered.error.isEmpty())throw AssetError(rendered.error.toStdString());auto image=rendered.image;
            if (!image.save(parser.value("snapshot"), "PNG")) throw AssetError("无法写入 PNG 图片。");
            return 0;
        }
        const auto data=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if(!QDir().mkpath(data))throw AssetError("无法创建桌宠的用户数据目录。");
        const auto address="MikuMikuPerch-"+QString::fromLatin1(QCryptographicHash::hash(data.toUtf8(),QCryptographicHash::Sha256).toHex().left(24));
        QLockFile lock(QDir(data).filePath("desktop.lock"));
        lock.setStaleLockTime(0);
        if(!lock.tryLock(0))
        {
            QLocalSocket client;
            client.connectToServer(address);
            if(!client.waitForConnected(1500))throw AssetError("桌宠已在运行，但主窗口未响应。");
            QJsonObject command{{"model",input.isEmpty()?QString():QFileInfo(input).absoluteFilePath()},{"pluginCommand",parser.value("plugin-command")}};
            client.write(QJsonDocument(command).toJson(QJsonDocument::Compact)+"\n");
            client.flush();if(client.bytesToWrite())client.waitForBytesWritten(1500);
            client.disconnectFromServer();return 0;
        }
        DesktopSession session(shaders);
        QLocalServer server;
        QLocalServer::removeServer(address);
        server.setSocketOptions(QLocalServer::UserAccessOption);
        if(!server.listen(address))throw AssetError(server.errorString().toStdString());
        QObject::connect(&server,&QLocalServer::newConnection,&session,[&]{
            while(auto *socket=server.nextPendingConnection())
            {
                socket->setReadBufferSize(16385);
                QObject::connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
                auto read=[socket,&session]{
                    if(socket->bytesAvailable()>16384){socket->abort();return;}
                    if(!socket->canReadLine())return;
                    const auto command=QJsonDocument::fromJson(socket->readLine()).object();
                    if(command.contains("model"))session.activate(command.value("model").toString(),false);
                    if(command.contains("pluginCommand")&&!command.value("pluginCommand").toString().isEmpty())session.command(command.value("pluginCommand").toString());
                    socket->disconnectFromServer();
                };
                QObject::connect(socket,&QLocalSocket::readyRead,&session,read);
                read();
            }
        });
        QTimer::singleShot(0,&session,[&]{const auto command=parser.value("plugin-command");if(command.isEmpty()||!input.isEmpty())session.start(input,false);if(!command.isEmpty())session.command(command);});
        return app.exec();
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        if (!parser.isSet("snapshot")) QMessageBox::critical(nullptr, QObject::tr("启动失败"), QString::fromUtf8(e.what()));
        return 1;
    }
}
