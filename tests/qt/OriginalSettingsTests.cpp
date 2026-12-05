// SPDX-License-Identifier: GPL-3.0-only
#include "PetMotion.hpp"
#include "QtTestSupport.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/Conversation.hpp"
#include "services/ConversationApi.hpp"
#include "services/DesktopTools.hpp"
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDialog>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextStream>
#include <QImage>
#include <cstdio>
#include <stdexcept>

using namespace mmp::qtapp;
namespace {
void require(bool value,const char *why) { if(!value)throw std::runtime_error(why); }
bool samePath(const QString &left,const QString &right) {
    const QFileInfo a(left),b(right);
    return !a.canonicalFilePath().isEmpty()&&a.canonicalFilePath()==b.canonicalFilePath();
}
bool sameFiles(const QStringList &left,const QStringList &right) {
    if(left.size()!=right.size())return false;
    for(int i=0;i<left.size();++i)if(!samePath(left[i],right[i]))return false;
    return true;
}
QSettings preferences() {
    return QSettings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);
}
int child(const QStringList &args) {
    const auto scenario=args[2],model=args[3],clip=args[4];
    auto settings=preferences();
    if(scenario=="current") {
        settings.setValue("Mascot/Model",model);settings.setValue("talk/model","user-picked-model");
        settings.setValue("talk/api",false);settings.setValue("talk/memory",true);
        PetMotion saved(args[6]);saved.setCharacterPath(model.toStdU16String());
        QString error;require(saved.setVmdList(VmdUse::Idle,{QDir(args[6]).filePath("hmm.vmd")},error),"cannot configure current idle motion");
    }
    settings.sync();
    DesktopTools tools;
    const auto models=tools.savedCharacters();
    if(scenario=="mixed") {
        require(settings.value("Mascot/Height").toInt()==420&&settings.value("Mascot/Scale").toInt()==130,"mixed-case original INI lost desktop size settings");
        require(QCoreApplication::translate("QObject","知道了")==QStringLiteral("Got it"),"mixed-case original INI lost the selected UI language");
    }
    if(scenario=="toon")require(samePath(settings.value("Mascot/ToonFolder").toString(),QDir(QCoreApplication::applicationDirPath()).filePath("shared-toon")),"relative original toon folder did not resolve against executable directory");
    require(models.size()==(scenario=="six"?6:1),"original relative PMX path did not resolve against executable directory");
    PetMotion motion(args[6]);motion.setCharacterPath(models.front().toStdU16String());
    require(sameFiles(motion.files(VmdUse::Idle),scenario=="current"?QStringList{QDir(args[6]).filePath("hmm.vmd")}:QStringList{clip}),"original idle VMD did not restore, or an explicit current motion was replaced");
    const QString expected=scenario=="current"?"user-picked-model":"original-model";
    require(settings.value("talk/model").toString()==expected,"original chat model missing or existing Qt setting overwritten");
    require(settings.value("talk/memory",true).toBool()==(scenario=="current"),"original memory opt-out lost");
    if(scenario!="current") {
        require(sameFiles(motion.files(VmdUse::Click),QStringList{clip}),"original click VMD did not restore");
        {
            QMenu menu;motion.populateMenu(menu);
            auto *wave=menu.findChild<QAction*>("petEnable_wave");
            require(wave && !wave->isChecked(),"original disabled gesture was not applied");
        }
        require(settings.value("talk/initiative",true).toBool()==false,"original initiative opt-out lost");
        require(settings.value("talk/styleStrength").toDouble()==(scenario=="zero"?0.:1.5),"original voice style percent was not converted");
    }
    QWidget pet;
    auto actor=std::shared_ptr<mmp::Character>(openOriginalModel(models.front().toStdU16String()));
    if(scenario=="toon") {
        const auto state=actor->CurrentState();const auto texture=state->scene.materials.front().textures.at("toon").texture;
        require(texture>=0&&samePath(QString::fromStdU16String(state->scene.model->textures.at(size_t(texture)).path.u16string()),QDir(QCoreApplication::applicationDirPath()).filePath("shared-toon/toon01.bmp")),"original relative toon texture was not used by the real PMX backend");
    }
    Conversation chat(pet,actor,motion,[]{return PetActivity::Idle;},[](int){},[]{});
    require(ConversationApi::instance().enabled()==(scenario!="current"),"original API switch not applied");
    if(scenario!="current") {
        bool captured=false,styleValid=false;
        QMenu menu;chat.populateMenu(menu);
        QTimer::singleShot(0,[&]{for(auto *w:QApplication::topLevelWidgets())if(w->objectName()=="petTalkSettings") {
            auto *dialog=qobject_cast<QDialog*>(w);
            for(auto *spin:dialog->findChildren<QSpinBox*>()) if(spin->value()==27)captured=true;
            if(auto *strength=dialog->findChild<QDoubleSpinBox*>())styleValid=strength->value()==(scenario=="zero"?0.:1.5);
            dialog->reject();
        }});
        menu.findChild<QAction*>("petConfigureTalk")->trigger();
        require(styleValid,"original zero voice style strength was clamped by the settings control");
        require(captured,"original character speaker ID was not restored in the real voice settings");
    }
    if(scenario=="six") for(int i=1;i<6;++i) {
        PetMotion other(args[6]);other.setCharacterPath(models[i].toStdU16String());
        require(sameFiles(other.files(VmdUse::Idle),QStringList{clip}),"additional character's idle playlist did not restore");
    }
    // Reopening the services must neither repeat initialization nor undo user choices.
    settings.setValue("talk/model","later-model");settings.sync();
    DesktopTools again;
    require(preferences().value("talk/model").toString()=="later-model","original conversion is not idempotent");
    std::puts("original playlists, relative paths, conversation opt-outs, API and explicit Qt values passed");
    return 0;
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv);perchtest::ApplicationPaths paths(app,"PerchOriginalSettingsTest");
    try {
        const auto args=app.arguments();
        if(args.size()>1 && args[1]=="--child")return child(args);
        require(args.size()==3,"pass PMX and idle directory");
        int failures=0;
        for(const QString scenario:{"fresh","six","current","zero","mixed","toon"}) {
            QTemporaryDir temp;require(temp.isValid(),"cannot create original fixture directory");
            const auto driver=temp.filePath(QFileInfo(app.applicationFilePath()).fileName());
            require(QFile::copy(app.applicationFilePath(),driver),"cannot copy original test driver");
            require(QFile::setPermissions(driver,QFile::permissions(driver)|QFile::ExeOwner),"cannot make test driver executable");
            const auto model=temp.filePath(QStringLiteral("旧模型.pmx"));
            require(QFile::copy(args[1],model),"cannot copy PMX");
            for(const QString texture:{"pmx-fixture-base.png","pmx-fixture-sphere.png"})
                require(QFile::copy(QDir(QFileInfo(args[1]).absolutePath()).filePath(texture),temp.filePath(texture)),"cannot copy PMX texture");
            const auto clip=temp.filePath(QStringLiteral("待机.vmd"));
            require(QFile::copy(QDir(args[2]).filePath("kneebend.vmd"),clip),"cannot copy VMD");
            QTcpServer port;require(port.listen(QHostAddress::LocalHost),"cannot reserve API port");
            const auto apiPort=port.serverPort();port.close();
            QFile ini(temp.filePath("MikuMikuPerch.ini"));require(ini.open(QIODevice::WriteOnly),"cannot write original INI");
            QTextStream out(&ini);out.setEncoding(QStringConverter::Utf16LE);out.setGenerateByteOrderMark(true);
            if(scenario=="mixed")out << "[mascot]\nheight=420\nscale=130\nlanguage=en\n";
            if(scenario=="toon") {
                require(QDir(temp.path()).mkpath("shared-toon"),"cannot create toon folder");
                QImage toon(2,2,QImage::Format_RGB32);toon.fill(Qt::red);require(toon.save(temp.filePath("shared-toon/toon01.bmp")),"cannot create shared toon texture");
                out << "[Mascot]\nToonDir=shared-toon\n";
            }
            out << "[Mascot]\nSizeVersion=2\nModel=旧模型.pmx\nIdleMotion=待机.vmd\nClickMotion=待机.vmd\nChatModel=original-model\nChatMemory=0\nChatInitiative=0\nVoiceStyleStrength=" << (scenario=="zero"?0:150) << "\nOwnGestures=1\nOwnDisabledGestures=wave\nVoiceSpeaker=27\nApi=1\nApiPort=" << apiPort << "\nAlbumHotkey=0\nUpdateCheck=0\n";
            if(scenario=="six")for(int slot=2;slot<=6;++slot) {
                const auto name=QString("role%1.pmx").arg(slot);
                require(QFile::copy(args[1],temp.filePath(name)),"cannot copy additional original character");
                out << "[Mascot" << slot << "]\nModel=" << name << "\nIdleMotion=待机.vmd\nVoiceSpeaker=" << 26+slot << '\n';
            }
            out.flush();ini.close();
            QProcess process;auto env=QProcessEnvironment::systemEnvironment();
            env.insert("XDG_CONFIG_HOME",temp.filePath("config"));env.insert("XDG_DATA_HOME",temp.filePath("data"));
            // On Windows AppConfigLocation uses APPDATA, not XDG.
            env.insert("APPDATA",temp.filePath("config"));env.insert("LOCALAPPDATA",temp.filePath("data"));
            process.setProcessEnvironment(env);process.setProcessChannelMode(QProcess::MergedChannels);
            process.setWorkingDirectory(QFileInfo(args[1]).absolutePath());
            process.start(driver,{"--child",scenario,model,clip,QString::number(apiPort),args[2]});
            require(process.waitForStarted() && process.waitForFinished(20000),"original subprocess failed");
            const auto output=process.readAll();std::fwrite(output.constData(),1,size_t(output.size()),stdout);
            if(process.exitStatus()!=QProcess::NormalExit || process.exitCode()!=0) {
                std::fprintf(stderr,"original scenario failed: %s\n",qPrintable(scenario));++failures;
            }
        }
        require(failures==0,"original compatibility scenarios failed");
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
