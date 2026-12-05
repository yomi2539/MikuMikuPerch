// SPDX-License-Identifier: GPL-3.0-only
#include "QtTestSupport.hpp"
#include "DesktopSession.hpp"
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/DesktopTools.hpp"
#include "../../src/Bond.hpp"
#include "../../src/Planner.hpp"
#include <QAction>
#include <QDialog>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>
using namespace mmp::qtapp;
using namespace MikuMikuPerch;
using namespace perchtest;
namespace {
QSettings settings(){return QSettings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);}
QList<DesktopPet*> pets(){QList<DesktopPet*> out;for(auto *w:QApplication::topLevelWidgets())if(auto *p=dynamic_cast<DesktopPet*>(w))out<<p;return out;}
long long points(const QString &model){Bond bond;std::wstring error;bond.Load(model.toStdWString(),error);require(error.empty(),"signed bond file could not be reloaded");return bond.Points();}
QDialog *planner(){for(auto *w:QApplication::topLevelWidgets())if(w->isVisible()&&w->objectName()=="desktopPlannerDialog")return qobject_cast<QDialog*>(w);return nullptr;}
void completeTask(QDialog &dialog,const QString &text){
    auto *edit=dialog.findChild<QLineEdit*>("newTodo");require(edit,"missing task input");edit->setText(text);QMetaObject::invokeMethod(edit,"returnPressed");
    QListWidget *list=nullptr;for(auto *candidate:dialog.findChildren<QListWidget*>())for(int i=0;i<candidate->count();++i)if(candidate->item(i)->text()==text){list=candidate;list->setCurrentRow(i);}
    require(list,"added task did not appear");
    for(auto *button:dialog.findChildren<QPushButton*>())if(button->text()==QStringLiteral("完成选中的待办")){button->click();return;}
    throw std::runtime_error("missing completion action");
}
}
int main(int argc,char **argv){QApplication app(argc,argv);ApplicationPaths paths(app,"PerchSecretaryTest");
    try {
        require(argc==4,"MODE MODEL SHADERS required");const QString mode=argv[1],model=QFileInfo(QString::fromLocal8Bit(argv[2])).absoluteFilePath();
        auto config=settings();config.setValue("Mascot/Language","zh_CN");config.setValue("Mascot/AutoBehavior",false);config.setValue("Mascot/WindowMode",false);config.setValue("Mascot/AlbumHotkey",0);config.setValue("Mascot/UpdateCheck",false);config.setValue("talk/initiative",false);config.setValue("talk/bond",mode!="disabled");config.sync();
        if(mode=="todo"||mode=="disabled"||mode=="focus"||mode=="todo_failure") {
            QTemporaryDir temp;const auto peer=temp.filePath("peer.pmx");require(QFile::copy(model,peer),"cannot copy second character");
            for(const QString name:{"pmx-fixture-base.png","pmx-fixture-sphere.png"})require(QFile::copy(QDir(QFileInfo(model).absolutePath()).filePath(name),temp.filePath(name)),"cannot copy texture");
            if(mode=="focus"){config.setValue("focus/end",qlonglong(Now()+2));config.setValue("focus/resting",false);config.setValue("focus/round",0);config.sync();}
            DesktopSession::SurfacesFactory surfaces;
            if(mode=="focus")surfaces=[]{return std::make_unique<Surfaces>();};
            DesktopSession session{std::filesystem::path(argv[3]),nullptr,{},std::move(surfaces)};session.load(model.toStdU16String(),false);session.load(peer.toStdU16String(),false);waitUntil([]{return pets().size()==2;});
            if(mode=="focus") {
                waitUntil([&]{config.sync();return config.value("focus/resting").toBool();});
                require(points(model)==3 && points(peer)==3,"completed focus round did not reward all characters by three points");
            } else {
                pets().front()->findChild<QAction*>("desktopPlanner")->trigger();auto *dialog=planner();require(dialog,"planner did not open");
                if(mode=="todo_failure") {
                    auto *edit=dialog->findChild<QLineEdit*>("newTodo");edit->setText("audit task");QMetaObject::invokeMethod(edit,"returnPressed");
                    QListWidget *list=nullptr;QPushButton *done=nullptr;
                    for(auto *candidate:dialog->findChildren<QListWidget*>())if(candidate->count()&&candidate->item(0)->text()=="audit task")list=candidate;
                    for(auto *button:dialog->findChildren<QPushButton*>())if(button->text()==QStringLiteral("完成选中的待办"))done=button;
                    require(list&&done,"missing completion controls");list->setCurrentRow(0);
                    const auto file=QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("planner.txt");
                    require(QFile::rename(file,file+".backup")&&QDir().mkpath(file),"cannot simulate planner write failure");
                    done->click();require(list->count()==1&&points(model)==0,"failed task save removed the task or awarded points");
                    require(QDir(file).removeRecursively()&&QFile::rename(file+".backup",file),"cannot restore writable planner");list->setCurrentRow(0);done->click();
                } else completeTask(*dialog,"audit task");
                require(points(model)==(mode=="disabled"?0:2)&&points(peer)==(mode=="disabled"?0:2),"completed task did not reward all characters by two points, or ignored bond opt-out");
                if(mode=="todo") {
                    for(int i=0;i<4;++i)completeTask(*dialog,QString("daily task %1").arg(i));
                    require(points(model)==6 && points(peer)==6,"to-do rewards exceeded the original daily six-point cap");
                }
            }
        } else {
            QDateTime noon(QDate::currentDate(),QTime(12,0));
            auto surface=std::make_unique<Surfaces>();auto *input=surface.get();if(mode=="idle")input->idle=900;
            if(mode=="idle"){config.setValue("focus/end",noon.toSecsSinceEpoch()+3600);config.setValue("focus/resting",false);config.sync();}
            const auto due=mode=="future"?noon.date().addDays(2):(mode=="busy"?noon.date():noon.date().addDays(1));
            if(mode.startsWith("alarm")){Planner seeded;seeded.AddAlarm({0,noon.toSecsSinceEpoch()-1,L"alarm audit",60,0});require(seeded.Save(),"cannot seed alarm");}
            else if(mode!="idle"){Planner seeded;seeded.AddTodo(L"deadline audit",noon.date().toString(Qt::ISODate).toStdWString(),due.toString(Qt::ISODate).toStdWString());require(seeded.Save(),"cannot seed deadline");}
            auto actor=std::shared_ptr<mmp::Character>(openOriginalModel(std::filesystem::path(argv[2])));
            DesktopPet pet(actor,std::filesystem::path(argv[3]),[]{},[]{},std::move(surface));bool busy=mode=="busy"||mode.startsWith("alarm");pet.setConversationHandlers([]{},[](bool){},[](double){},[&]{return busy;});
            DesktopTools tools(nullptr,[&]{return noon;});QStringList notices;tools.bind(pet,[]{},[]{},[&](const QString &text){notices<<text;});pet.show();
            wait(1300);
            if(mode.startsWith("alarm")) {
                require(notices.isEmpty(),"alarm interrupted a conversation without the original grace period");
                if(mode!="alarm_wait")busy=false;
                waitUntil([&]{return !notices.isEmpty();},11000);
                require(notices.join('\n').contains("alarm audit"),"pending alarm was lost");
                QDialog *choice=nullptr;for(auto *w:QApplication::topLevelWidgets())if(w->objectName()=="desktopAlarmChoice")choice=qobject_cast<QDialog*>(w);
                require(choice && choice->isVisible(),"alarm acknowledge/snooze controls were not shown");
                auto *button=choice->findChild<QPushButton*>((mode=="alarm_snooze"||mode=="alarm_failure")?"snoozeAlarm":"acknowledgeAlarm");require(button,"missing alarm response button");
                if(mode=="alarm_failure") {
                    const auto file=QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("planner.txt");
                    require(QFile::rename(file,file+".backup")&&QDir().mkpath(file),"cannot simulate snooze save failure");
                    button->click();require(choice->isVisible(),"failed snooze dismissed the reminder");
                    require(QDir(file).removeRecursively()&&QFile::rename(file+".backup",file),"cannot restore planner");
                }
                button->click();
                Planner reload;reload.Load();
                if(mode=="alarm_snooze"||mode=="alarm_failure")require(reload.Alarms().size()==1&&reload.Alarms().front().due==noon.toSecsSinceEpoch()+300&&reload.Alarms().front().days==0&&reload.Alarms().front().timerSeconds==0,"snooze did not schedule an ordinary reminder in five minutes");
                else require(reload.Alarms().empty(),"acknowledgement recreated an alarm");
            } else if(mode=="idle")require(!tools.focusing(),"focus mode did not stop after fifteen minutes away");
            else if(mode=="future")require(notices.isEmpty(),"deadline more than one day away was announced early");
            else if(mode=="busy") {
                require(notices.isEmpty(),"deadline interrupted an active conversation");busy=false;waitUntil([&]{return !notices.isEmpty();});
            } else require(notices.join('\n').contains("deadline audit"),"tomorrow's deadline was not announced");
            if(mode=="tomorrow"||mode=="busy") {
                const auto count=notices.size();wait(1300);require(notices.size()==count,"deadline repeated within the same day");
                Planner reload;reload.Load();require(reload.Todos().front().told==noon.date().toString(Qt::ISODate).toStdWString(),"deadline notice did not persist its day");
            }
        }
        std::puts("original secretary reward/timing scenario passed");
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
